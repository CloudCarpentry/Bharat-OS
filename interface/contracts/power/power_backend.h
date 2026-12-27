#ifndef BHARAT_POWER_BACKEND_H
#define BHARAT_POWER_BACKEND_H

/*
 * Bharat-OS Hardware-Neutral Power & PMIC Backend Contract (BH-MOB-036)
 *
 * Isolates battery, charger, fuel gauge, regulator, thermal, and suspend
 * backends from policy services. Physical PMIC drivers (AXP803, Qualcomm,
 * MediaTek, USB-PD, ACPI/EC, generic I2C/SPI fuel gauges) implement this
 * interface in future work packages; unsupported physical hardware must fail
 * closed with BH_PWR_ERR_UNSUPPORTED.
 */

#include <stdint.h>
#include "bharat_battery_v1.h"
#include "bharat_charger_v1.h"
#include "bharat_power_policy_v1.h"
#include "bharat_thermal_v1.h"

#define BH_BACKEND_CAP_BATTERY          (1U << 0)
#define BH_BACKEND_CAP_CHARGER          (1U << 1)
#define BH_BACKEND_CAP_THERMAL          (1U << 2)
#define BH_BACKEND_CAP_SUSPEND          (1U << 3)
#define BH_BACKEND_CAP_CHARGING_CONTROL (1U << 4)
#define BH_BACKEND_CAP_SIMULATION       (1U << 5)

typedef enum bh_power_backend_family {
    BH_PMIC_FAMILY_NONE = 0,
    BH_PMIC_FAMILY_SIMULATED = 1,
    BH_PMIC_FAMILY_AXP803 = 2,
    BH_PMIC_FAMILY_QUALCOMM_PMIC = 3,
    BH_PMIC_FAMILY_MEDIATEK_PMIC = 4,
    BH_PMIC_FAMILY_USB_PD = 5,
    BH_PMIC_FAMILY_ACPI_EC = 6,
    BH_PMIC_FAMILY_GENERIC_I2C_FG = 7
} bh_power_backend_family_t;

typedef struct bh_power_source_info {
    uint8_t  external_power_online;
    uint8_t  battery_present;
    uint8_t  validity;    /* bh_pwr_data_validity_t */
    uint8_t  data_source; /* bh_pwr_data_source_t */
    uint64_t timestamp_ns;
} bh_power_source_info_t;

typedef struct bh_power_backend_ops {
    bh_pwr_status_t (*probe)(void *ctx);
    bh_pwr_status_t (*get_capabilities)(void *ctx, bh_power_capabilities_v1_t *out);
    bh_pwr_status_t (*get_battery_info)(void *ctx, bh_battery_info_v1_t *out);
    bh_pwr_status_t (*get_charger_info)(void *ctx, bh_charger_info_v1_t *out);
    bh_pwr_status_t (*get_temperature)(void *ctx, bh_thermal_zone_id_t zone, bh_thermal_zone_reading_v1_t *out);
    bh_pwr_status_t (*get_power_source)(void *ctx, bh_power_source_info_t *out);
    bh_pwr_status_t (*get_event)(void *ctx, bh_power_event_v1_t *out);
    bh_pwr_status_t (*request_power_policy)(void *ctx, const bh_charging_policy_req_v1_t *req);
    bh_pwr_status_t (*suspend)(void *ctx, uint8_t target_state);
    bh_pwr_status_t (*resume)(void *ctx, uint8_t wake_source);
} bh_power_backend_ops_t;

typedef struct bh_power_backend {
    const char *name;
    bh_power_backend_family_t family;
    const bh_power_backend_ops_t *ops;
    void *ctx;
} bh_power_backend_t;

#endif /* BHARAT_POWER_BACKEND_H */
