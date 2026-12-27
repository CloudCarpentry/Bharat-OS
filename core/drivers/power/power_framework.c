#include "power_framework.h"
#include <stddef.h>
#include <string.h>

static int fw_streq(const char *a, const char *b) {
    if (!a || !b) {
        return 0;
    }
    return strcmp(a, b) == 0;
}

void bh_pwr_fw_init(bh_power_framework_t *fw) {
    if (!fw) {
        return;
    }
    memset(fw, 0, sizeof(*fw));
}

bh_pwr_status_t bh_pwr_fw_register(bh_power_framework_t *fw, const bh_power_backend_t *backend) {
    if (!fw || !backend || !backend->name || !backend->ops) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (fw->backend_count >= BH_PWR_FW_MAX_BACKENDS) {
        return BH_PWR_ERR_QUEUE_FULL;
    }
    for (uint32_t i = 0; i < fw->backend_count; ++i) {
        if (fw_streq(fw->backends[i]->name, backend->name)) {
            return BH_PWR_ERR_INVALID_ARG;
        }
    }
    fw->backends[fw->backend_count++] = backend;
    return BH_PWR_OK;
}

bh_pwr_status_t bh_pwr_fw_select(bh_power_framework_t *fw, const char *name) {
    if (!fw || !name) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    for (uint32_t i = 0; i < fw->backend_count; ++i) {
        if (fw_streq(fw->backends[i]->name, name)) {
            fw->active = fw->backends[i];
            fw->probed = 0U;
            return BH_PWR_OK;
        }
    }
    return BH_PWR_ERR_NOT_FOUND;
}

bh_pwr_status_t bh_pwr_fw_probe(bh_power_framework_t *fw) {
    if (!fw || !fw->active || !fw->active->ops || !fw->active->ops->probe) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    bh_pwr_status_t st = fw->active->ops->probe(fw->active->ctx);
    fw->probed = (st == BH_PWR_OK) ? 1U : 0U;
    return st;
}

bh_pwr_status_t bh_pwr_fw_get_capabilities(bh_power_framework_t *fw, bh_power_capabilities_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->active->ops || !fw->active->ops->get_capabilities) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    return fw->active->ops->get_capabilities(fw->active->ctx, out);
}

bh_pwr_status_t bh_pwr_fw_get_battery_info(bh_power_framework_t *fw, bh_battery_info_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->get_battery_info) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    return fw->active->ops->get_battery_info(fw->active->ctx, out);
}

bh_pwr_status_t bh_pwr_fw_get_charger_info(bh_power_framework_t *fw, bh_charger_info_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->get_charger_info) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    return fw->active->ops->get_charger_info(fw->active->ctx, out);
}

bh_pwr_status_t bh_pwr_fw_get_temperature(bh_power_framework_t *fw, bh_thermal_zone_id_t zone, bh_thermal_zone_reading_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->get_temperature) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    return fw->active->ops->get_temperature(fw->active->ctx, zone, out);
}

bh_pwr_status_t bh_pwr_fw_get_power_source(bh_power_framework_t *fw, bh_power_source_info_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->get_power_source) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    return fw->active->ops->get_power_source(fw->active->ctx, out);
}

bh_pwr_status_t bh_pwr_fw_get_event(bh_power_framework_t *fw, bh_power_event_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->get_event) {
        return BH_PWR_ERR_UNAVAILABLE;
    }
    return fw->active->ops->get_event(fw->active->ctx, out);
}

bh_pwr_status_t bh_pwr_fw_request_power_policy(bh_power_framework_t *fw, const bh_charging_policy_req_v1_t *req) {
    if (!req) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->request_power_policy) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    return fw->active->ops->request_power_policy(fw->active->ctx, req);
}

bh_pwr_status_t bh_pwr_fw_suspend(bh_power_framework_t *fw, uint8_t target_state) {
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->suspend) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    return fw->active->ops->suspend(fw->active->ctx, target_state);
}

bh_pwr_status_t bh_pwr_fw_resume(bh_power_framework_t *fw, uint8_t wake_source) {
    if (!fw || !fw->active || !fw->probed || !fw->active->ops || !fw->active->ops->resume) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    return fw->active->ops->resume(fw->active->ctx, wake_source);
}
