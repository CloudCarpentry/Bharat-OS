# Bharat-OS Native Power, Battery, Charging and Thermal Management (BH-MOB-WP-004)

## 1. Overview and Layering

WP-004 establishes a reusable, hardware-neutral power, battery, charging, and thermal policy layer for battery-powered Bharat-OS devices (smartphones, laptops, tablets, smartwatches, drones, and robotics) without modifying core kernel scheduling, memory management, IPC, or the existing automotive `core/services/power_mode/` state machine.

| Layer | Location | Responsibility |
|---|---|---|
| **IPC Contracts (v1)** | `interface/contracts/power/` | Versioned fixed-width wire structs (`bharat_battery_v1.h`, `bharat_charger_v1.h`, `bharat_power_policy_v1.h`, `bharat_thermal_v1.h`, `power_backend.h`) |
| **Driver Framework & Backends** | `core/drivers/power/` | Hardware-neutral PMIC/battery/charger/thermal registry, fail-closed physical PMIC stubs, deterministic simulator (`simulation/`) |
| **Policy Service** | `core/services/device_power/` | `battery_monitor`, `charging_policy`, `power_events`, `power_state`, `thermal_policy_svc`, authenticated IPC adapter (`power_backend_adapter`) |
| **Native SDK & CLI** | `interface/sdk/power/` | Graphics-independent `bharat_power_sdk` + `battery_client` + `powerctl` diagnostic CLI |

## 2. Measurement Provenance and Validity

Every telemetry reading explicitly distinguishes:
- **Validity**: `BH_PWR_VAL_AVAILABLE`, `BH_PWR_VAL_UNKNOWN`, `BH_PWR_VAL_STALE`, `BH_PWR_VAL_UNSUPPORTED`
- **Source**: `BH_PWR_SRC_NONE`, `BH_PWR_SRC_SIMULATED`, `BH_PWR_SRC_PHYSICAL`

Units are standardized across all architectures: microvolts (`uV`), microamps (`uA`), microamp-hours (`uAh`), millidegrees Celsius (`mC`), seconds (`s`), and nanoseconds (`ns`). Fabricated readings are never returned when sensors or backends are unavailable.

## 3. Hardware-Neutral PMIC Framework

`power_framework.h` defines `bh_power_backend_ops_t` (`probe`, `get_capabilities`, `get_battery_info`, `get_charger_info`, `get_temperature`, `get_power_source`, `get_event`, `request_power_policy`, `suspend`, `resume`).

Physical PMIC families (`AXP803`, Qualcomm PMIC, MediaTek PMIC, USB-PD, ACPI/EC, generic I2C/SPI fuel gauges) have explicit fail-closed stubs in `core/drivers/power/pmic/pmic_unsupported.c` returning `BH_PWR_ERR_UNSUPPORTED` until verified board-specific drivers are implemented.

## 4. Power Profiles, Device Lifecycle, and Thermal Policy

- **Power Profiles**: `Performance`, `Balanced`, `Battery Saver`, `Ultra Saver`, `Charging`, `Thermal Limited`, `Suspended`.
- **Device Lifecycle**: `Active -> ScreenDimmed -> ScreenOff -> SuspendPending -> Suspended -> Waking -> Active`, plus `Protected` on critical power or thermal events with controlled recovery. Wake locks / suspend inhibitors block `Suspended`, and backend rejection or unsupported suspend rolls back cleanly without falsely reporting `Suspended`.
- **Thermal Policy**: Supports 8 logical zones (`CPU`, `GPU`, `Battery`, `PMIC`, `Charger`, `Enclosure`, `Modem`, `Camera/ISP`) with board-configurable trip points and hysteresis.

## 5. Build-Time Configuration & Device-Type Matrix

Compile-time CMake options in `core/drivers/power/CMakeLists.txt` and `core/services/device_power/CMakeLists.txt` (`BHARAT_POWER_MANAGEMENT`, `BHARAT_POWER_BACKEND_SIMULATED`, `BHARAT_POWER_PHYSICAL_PMIC`, `BHARAT_DEVICE_POWER_SERVICE`) allow trimming per product variant:

| Feature | Mobile | Laptop | Watch | Server | Drone |
|---|---|---|---|---|---|
| Battery management | Yes | Yes | Yes | Optional | Yes |
| Charging policy | Yes | Yes | Yes | No | Optional |
| Thermal policy | Yes | Yes | Yes | Yes | Yes |
| Energy accounting | Yes | Yes | Optional | Yes | Yes |
| Display power policy | Yes | Yes | Yes | Optional | No |
| Deep idle / System suspend | Yes | Yes | Yes | Optional | Restricted |
| Mission energy reserve | No | No | No | No | Yes |

## 6. GUI Integration API (for WP-003)

`interface/sdk/power/bharat_power_sdk.h` is graphics-independent. Future mobile GUI (WP-003) and desktop widgets connect via `bh_power_client_init()` and call `bh_power_get_battery_info()`, `bh_power_get_charger_info()`, `bh_power_get_thermal_info()`, `bh_power_get_status()`, `bh_power_set_profile()`, `bh_power_set_charging_policy()`, and `bh_power_poll_event()`.

## 7. Verification Scope Distinction

- **Host Simulation**: Verified via `quality/tests/power/test_power_wp004.c` (with ASan + UBSan) using deterministic injectable monotonic clock and `BH_PWR_SRC_SIMULATED`.
- **QEMU Runtime**: Headless/mobile builds verified across ARM64, RISC-V64, and x86_64; physical PMIC remains `UNSUPPORTED`.
- **Physical Hardware Qualification**: **NOT_RUN** until physical board PMIC drivers are integrated in future work packages.
