#include "../power_framework.h"
#include <stddef.h>

/*
 * Explicitly unsupported physical PMIC / charger / fuel-gauge backends.
 * All operations fail closed with BH_PWR_ERR_UNSUPPORTED until verified
 * board-specific drivers are integrated in future work packages.
 */

static bh_pwr_status_t unsup_probe(void *ctx) {
    (void)ctx;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_caps(void *ctx, bh_power_capabilities_v1_t *out) {
    (void)ctx;
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    out->abi_version = BH_POWER_ABI_VERSION;
    out->backend_caps = 0U;
    out->data_source = BH_PWR_SRC_NONE;
    out->physical_pmic_present = 0U;
    out->hardware_suspend_supported = 0U;
    out->hardware_charging_ctrl = 0U;
    out->supported_profiles_mask = 0U;
    out->supported_wake_sources_mask = 0U;
    out->thermal_zone_count = 0U;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_bat(void *ctx, bh_battery_info_v1_t *out) {
    (void)ctx;
    (void)out;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_chg(void *ctx, bh_charger_info_v1_t *out) {
    (void)ctx;
    (void)out;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_temp(void *ctx, bh_thermal_zone_id_t zone, bh_thermal_zone_reading_v1_t *out) {
    (void)ctx;
    (void)zone;
    (void)out;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_src(void *ctx, bh_power_source_info_t *out) {
    (void)ctx;
    (void)out;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_evt(void *ctx, bh_power_event_v1_t *out) {
    (void)ctx;
    (void)out;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_policy(void *ctx, const bh_charging_policy_req_v1_t *req) {
    (void)ctx;
    (void)req;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_suspend(void *ctx, uint8_t target_state) {
    (void)ctx;
    (void)target_state;
    return BH_PWR_ERR_UNSUPPORTED;
}

static bh_pwr_status_t unsup_resume(void *ctx, uint8_t wake_source) {
    (void)ctx;
    (void)wake_source;
    return BH_PWR_ERR_UNSUPPORTED;
}

static const bh_power_backend_ops_t g_unsup_ops = {
    .probe = unsup_probe,
    .get_capabilities = unsup_caps,
    .get_battery_info = unsup_bat,
    .get_charger_info = unsup_chg,
    .get_temperature = unsup_temp,
    .get_power_source = unsup_src,
    .get_event = unsup_evt,
    .request_power_policy = unsup_policy,
    .suspend = unsup_suspend,
    .resume = unsup_resume
};

static const bh_power_backend_t g_axp803_stub = {
    .name = "axp803",
    .family = BH_PMIC_FAMILY_AXP803,
    .ops = &g_unsup_ops,
    .ctx = NULL
};

static const bh_power_backend_t g_qcom_stub = {
    .name = "qualcomm-pmic",
    .family = BH_PMIC_FAMILY_QUALCOMM_PMIC,
    .ops = &g_unsup_ops,
    .ctx = NULL
};

static const bh_power_backend_t g_mtk_stub = {
    .name = "mediatek-pmic",
    .family = BH_PMIC_FAMILY_MEDIATEK_PMIC,
    .ops = &g_unsup_ops,
    .ctx = NULL
};

static const bh_power_backend_t g_usbpd_stub = {
    .name = "usb-pd",
    .family = BH_PMIC_FAMILY_USB_PD,
    .ops = &g_unsup_ops,
    .ctx = NULL
};

static const bh_power_backend_t g_acpiec_stub = {
    .name = "acpi-ec",
    .family = BH_PMIC_FAMILY_ACPI_EC,
    .ops = &g_unsup_ops,
    .ctx = NULL
};

static const bh_power_backend_t g_i2cfg_stub = {
    .name = "generic-i2c-fg",
    .family = BH_PMIC_FAMILY_GENERIC_I2C_FG,
    .ops = &g_unsup_ops,
    .ctx = NULL
};

const bh_power_backend_t *bh_pmic_get_unsupported_backend(bh_power_backend_family_t family) {
    switch (family) {
        case BH_PMIC_FAMILY_AXP803:
            return &g_axp803_stub;
        case BH_PMIC_FAMILY_QUALCOMM_PMIC:
            return &g_qcom_stub;
        case BH_PMIC_FAMILY_MEDIATEK_PMIC:
            return &g_mtk_stub;
        case BH_PMIC_FAMILY_USB_PD:
            return &g_usbpd_stub;
        case BH_PMIC_FAMILY_ACPI_EC:
            return &g_acpiec_stub;
        case BH_PMIC_FAMILY_GENERIC_I2C_FG:
            return &g_i2cfg_stub;
        default:
            return NULL;
    }
}
