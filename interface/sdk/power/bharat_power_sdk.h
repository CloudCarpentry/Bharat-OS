#ifndef BHARAT_POWER_SDK_H
#define BHARAT_POWER_SDK_H

/*
 * Bharat-OS Native Power & Battery SDK (BH-MOB-041)
 *
 * Graphics-independent client library for mobile GUI (WP-003), desktop
 * battery widgets, Anku diagnostics, and system monitors. Communicates with
 * system.device_power over an abstract bounded IPC transport.
 */

#include <stdint.h>
#include "bharat_battery_v1.h"
#include "bharat_charger_v1.h"
#include "bharat_power_policy_v1.h"
#include "bharat_thermal_v1.h"

typedef bh_pwr_status_t (*bh_power_ipc_call_fn)(
    void *ctx,
    const bh_pwr_msg_header_t *req_hdr,
    const void *req_payload,
    uint32_t req_len,
    bh_pwr_msg_header_t *resp_hdr,
    void *resp_payload,
    uint32_t resp_cap,
    uint32_t *resp_len,
    uint32_t timeout_ms
);

typedef struct bh_power_client {
    bh_power_ipc_call_fn call_fn;
    void *transport_ctx;
    uint32_t next_seq;
    uint32_t timeout_ms;
    uint8_t connected;
    uint8_t reserved[3];
} bh_power_client_t;

void bh_power_client_init(bh_power_client_t *client,
                          bh_power_ipc_call_fn call_fn,
                          void *transport_ctx,
                          uint32_t timeout_ms);

void bh_power_client_disconnect(bh_power_client_t *client);

/* Power & Policy Queries/Controls */
bh_pwr_status_t bh_power_get_capabilities(bh_power_client_t *client, bh_power_capabilities_v1_t *out);
bh_pwr_status_t bh_power_get_status(bh_power_client_t *client, bh_power_status_v1_t *out);
bh_pwr_status_t bh_power_set_profile(bh_power_client_t *client, bh_power_profile_t profile);
bh_pwr_status_t bh_power_get_thermal_info(bh_power_client_t *client, bh_thermal_info_v1_t *out);
bh_pwr_status_t bh_power_request_lifecycle(bh_power_client_t *client, bh_device_lifecycle_state_t target);
bh_pwr_status_t bh_power_signal_wake(bh_power_client_t *client, bh_wake_source_t wake_source);
bh_pwr_status_t bh_power_acquire_wake_lock(bh_power_client_t *client, uint32_t lock_id);
bh_pwr_status_t bh_power_release_wake_lock(bh_power_client_t *client, uint32_t lock_id);
bh_pwr_status_t bh_power_poll_event(bh_power_client_t *client, bh_power_event_v1_t *out);

/* Battery & Charger Client API (implemented in battery_client.c) */
bh_pwr_status_t bh_power_get_battery_info(bh_power_client_t *client, bh_battery_info_v1_t *out);
bh_pwr_status_t bh_power_get_charger_info(bh_power_client_t *client, bh_charger_info_v1_t *out);
bh_pwr_status_t bh_power_set_charging_policy(bh_power_client_t *client, const bh_charging_policy_req_v1_t *req);

/* Human-readable formatting helpers for CLI & GUI consumers */
const char *bh_power_profile_name(bh_power_profile_t profile);
const char *bh_power_lifecycle_name(bh_device_lifecycle_state_t state);
const char *bh_power_source_name(bh_pwr_data_source_t src);
const char *bh_power_validity_name(bh_pwr_data_validity_t val);
const char *bh_thermal_severity_name(bh_thermal_severity_t sev);

#endif /* BHARAT_POWER_SDK_H */
