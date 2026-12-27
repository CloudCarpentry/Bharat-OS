#ifndef BHARAT_POWER_FRAMEWORK_H
#define BHARAT_POWER_FRAMEWORK_H

#include "power_backend.h"

#define BH_PWR_FW_MAX_BACKENDS 8U

typedef struct bh_power_framework {
    const bh_power_backend_t *backends[BH_PWR_FW_MAX_BACKENDS];
    uint32_t backend_count;
    const bh_power_backend_t *active;
    uint8_t probed;
} bh_power_framework_t;

void bh_pwr_fw_init(bh_power_framework_t *fw);
bh_pwr_status_t bh_pwr_fw_register(bh_power_framework_t *fw, const bh_power_backend_t *backend);
bh_pwr_status_t bh_pwr_fw_select(bh_power_framework_t *fw, const char *name);

bh_pwr_status_t bh_pwr_fw_probe(bh_power_framework_t *fw);
bh_pwr_status_t bh_pwr_fw_get_capabilities(bh_power_framework_t *fw, bh_power_capabilities_v1_t *out);
bh_pwr_status_t bh_pwr_fw_get_battery_info(bh_power_framework_t *fw, bh_battery_info_v1_t *out);
bh_pwr_status_t bh_pwr_fw_get_charger_info(bh_power_framework_t *fw, bh_charger_info_v1_t *out);
bh_pwr_status_t bh_pwr_fw_get_temperature(bh_power_framework_t *fw, bh_thermal_zone_id_t zone, bh_thermal_zone_reading_v1_t *out);
bh_pwr_status_t bh_pwr_fw_get_power_source(bh_power_framework_t *fw, bh_power_source_info_t *out);
bh_pwr_status_t bh_pwr_fw_get_event(bh_power_framework_t *fw, bh_power_event_v1_t *out);
bh_pwr_status_t bh_pwr_fw_request_power_policy(bh_power_framework_t *fw, const bh_charging_policy_req_v1_t *req);
bh_pwr_status_t bh_pwr_fw_suspend(bh_power_framework_t *fw, uint8_t target_state);
bh_pwr_status_t bh_pwr_fw_resume(bh_power_framework_t *fw, uint8_t wake_source);

/* Explicitly unsupported physical PMIC backends (fail closed until hardware drivers exist) */
const bh_power_backend_t *bh_pmic_get_unsupported_backend(bh_power_backend_family_t family);

#endif /* BHARAT_POWER_FRAMEWORK_H */
