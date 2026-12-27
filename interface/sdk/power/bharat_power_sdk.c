#include "bharat_power_sdk.h"
#include <string.h>

void bh_power_client_init(bh_power_client_t *client,
                          bh_power_ipc_call_fn call_fn,
                          void *transport_ctx,
                          uint32_t timeout_ms) {
    if (!client) {
        return;
    }
    memset(client, 0, sizeof(*client));
    client->call_fn = call_fn;
    client->transport_ctx = transport_ctx;
    client->next_seq = 1U;
    client->timeout_ms = timeout_ms > 0U ? timeout_ms : 1000U;
    client->connected = call_fn ? 1U : 0U;
}

void bh_power_client_disconnect(bh_power_client_t *client) {
    if (!client) {
        return;
    }
    client->connected = 0U;
    client->call_fn = NULL;
    client->transport_ctx = NULL;
}

bh_pwr_status_t bh_power_sdk_call(bh_power_client_t *client,
                                  bh_pwr_opcode_t opcode,
                                  const void *req_payload,
                                  uint32_t req_len,
                                  void *resp_payload,
                                  uint32_t resp_cap,
                                  uint32_t expected_resp_len) {
    if (!client || !client->connected || !client->call_fn) {
        return BH_PWR_ERR_UNAVAILABLE;
    }

    bh_pwr_msg_header_t req_hdr;
    req_hdr.abi_version = BH_POWER_ABI_VERSION;
    req_hdr.opcode = (uint16_t)opcode;
    req_hdr.seq = client->next_seq++;
    req_hdr.payload_len = req_len;
    req_hdr.status = 0;

    bh_pwr_msg_header_t resp_hdr;
    memset(&resp_hdr, 0, sizeof(resp_hdr));
    uint32_t actual_len = 0U;

    bh_pwr_status_t st = client->call_fn(client->transport_ctx,
                                         &req_hdr, req_payload, req_len,
                                         &resp_hdr, resp_payload, resp_cap, &actual_len,
                                         client->timeout_ms);
    if (st != BH_PWR_OK) {
        return st;
    }
    if (resp_hdr.abi_version != BH_POWER_ABI_VERSION || resp_hdr.seq != req_hdr.seq) {
        return BH_PWR_ERR_MALFORMED;
    }
    if (resp_hdr.status != BH_PWR_OK) {
        return (bh_pwr_status_t)resp_hdr.status;
    }
    if (expected_resp_len > 0U && actual_len != expected_resp_len) {
        return BH_PWR_ERR_MALFORMED;
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_power_get_capabilities(bh_power_client_t *client, bh_power_capabilities_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_GET_CAPABILITIES, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_pwr_status_t bh_power_get_status(bh_power_client_t *client, bh_power_status_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_GET_POWER_STATUS, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_pwr_status_t bh_power_set_profile(bh_power_client_t *client, bh_power_profile_t profile) {
    bh_power_profile_req_v1_t req;
    memset(&req, 0, sizeof(req));
    req.profile = (uint8_t)profile;
    return bh_power_sdk_call(client, BH_PWR_OP_SET_POWER_PROFILE, &req, sizeof(req), NULL, 0U, 0U);
}

bh_pwr_status_t bh_power_get_thermal_info(bh_power_client_t *client, bh_thermal_info_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_GET_THERMAL_INFO, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_pwr_status_t bh_power_request_lifecycle(bh_power_client_t *client, bh_device_lifecycle_state_t target) {
    bh_suspend_req_v1_t req;
    memset(&req, 0, sizeof(req));
    req.target_state = (uint8_t)target;
    return bh_power_sdk_call(client, BH_PWR_OP_REQUEST_SUSPEND, &req, sizeof(req), NULL, 0U, 0U);
}

bh_pwr_status_t bh_power_signal_wake(bh_power_client_t *client, bh_wake_source_t wake_source) {
    bh_suspend_req_v1_t req;
    memset(&req, 0, sizeof(req));
    req.wake_source = (uint8_t)wake_source;
    return bh_power_sdk_call(client, BH_PWR_OP_SIGNAL_WAKE, &req, sizeof(req), NULL, 0U, 0U);
}

bh_pwr_status_t bh_power_acquire_wake_lock(bh_power_client_t *client, uint32_t lock_id) {
    bh_suspend_req_v1_t req;
    memset(&req, 0, sizeof(req));
    req.wake_lock_id = lock_id;
    return bh_power_sdk_call(client, BH_PWR_OP_ACQUIRE_WAKE_LOCK, &req, sizeof(req), NULL, 0U, 0U);
}

bh_pwr_status_t bh_power_release_wake_lock(bh_power_client_t *client, uint32_t lock_id) {
    bh_suspend_req_v1_t req;
    memset(&req, 0, sizeof(req));
    req.wake_lock_id = lock_id;
    return bh_power_sdk_call(client, BH_PWR_OP_RELEASE_WAKE_LOCK, &req, sizeof(req), NULL, 0U, 0U);
}

bh_pwr_status_t bh_power_poll_event(bh_power_client_t *client, bh_power_event_v1_t *out) {
    if (!out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    return bh_power_sdk_call(client, BH_PWR_OP_POLL_EVENT, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

const char *bh_power_profile_name(bh_power_profile_t profile) {
    switch (profile) {
        case BH_PWR_PROFILE_PERFORMANCE: return "performance";
        case BH_PWR_PROFILE_BALANCED: return "balanced";
        case BH_PWR_PROFILE_BATTERY_SAVER: return "battery_saver";
        case BH_PWR_PROFILE_ULTRA_SAVER: return "ultra_saver";
        case BH_PWR_PROFILE_CHARGING: return "charging";
        case BH_PWR_PROFILE_THERMAL_LIMITED: return "thermal_limited";
        case BH_PWR_PROFILE_SUSPENDED: return "suspended";
        default: return "unknown";
    }
}

const char *bh_power_lifecycle_name(bh_device_lifecycle_state_t state) {
    switch (state) {
        case BH_DEV_STATE_ACTIVE: return "Active";
        case BH_DEV_STATE_SCREEN_DIMMED: return "ScreenDimmed";
        case BH_DEV_STATE_SCREEN_OFF: return "ScreenOff";
        case BH_DEV_STATE_SUSPEND_PENDING: return "SuspendPending";
        case BH_DEV_STATE_SUSPENDED: return "Suspended";
        case BH_DEV_STATE_WAKING: return "Waking";
        case BH_DEV_STATE_PROTECTED: return "Protected";
        default: return "Unknown";
    }
}

const char *bh_power_source_name(bh_pwr_data_source_t src) {
    switch (src) {
        case BH_PWR_SRC_NONE: return "none";
        case BH_PWR_SRC_SIMULATED: return "simulated";
        case BH_PWR_SRC_PHYSICAL: return "physical";
        default: return "unknown";
    }
}

const char *bh_power_validity_name(bh_pwr_data_validity_t val) {
    switch (val) {
        case BH_PWR_VAL_AVAILABLE: return "available";
        case BH_PWR_VAL_STALE: return "stale";
        case BH_PWR_VAL_UNSUPPORTED: return "unsupported";
        case BH_PWR_VAL_UNKNOWN:
        default:
            return "unknown";
    }
}

const char *bh_thermal_severity_name(bh_thermal_severity_t sev) {
    switch (sev) {
        case BH_THERMAL_SEV_NORMAL: return "normal";
        case BH_THERMAL_SEV_WARM: return "warm";
        case BH_THERMAL_SEV_HOT: return "hot";
        case BH_THERMAL_SEV_CRITICAL: return "critical";
        default: return "unknown";
    }
}
