#include "bharat_power_sdk.h"
#include <stddef.h>

extern bh_pwr_status_t bh_power_sdk_call(bh_power_client_t *client,
                                         bh_pwr_opcode_t opcode,
                                         const void *req_payload,
                                         uint32_t req_len,
                                         void *resp_payload,
                                         uint32_t resp_cap,
                                         uint32_t expected_resp_len);

bh_pwr_status_t bh_power_get_battery_info(bh_power_client_t *client, bh_battery_info_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_GET_BATTERY_INFO, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_pwr_status_t bh_power_get_charger_info(bh_power_client_t *client, bh_charger_info_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_GET_CHARGER_INFO, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_pwr_status_t bh_power_set_charging_policy(bh_power_client_t *client, const bh_charging_policy_req_v1_t *req) {
    if (!req) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_SET_CHARGING_POLICY, req, sizeof(*req), NULL, 0U, 0U);
}
