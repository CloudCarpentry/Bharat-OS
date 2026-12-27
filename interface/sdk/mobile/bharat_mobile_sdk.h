#ifndef BHARAT_MOBILE_SDK_H
#define BHARAT_MOBILE_SDK_H

/*
 * Bharat-OS Native Mobile SDK Client Library (BH-MOB-024)
 *
 * Independent of LVGL and GUI code. Communicates with mobile.telephony over
 * an abstract bounded IPC transport (namesvc + bharat_ipc_call on target, or
 * authenticated envelope transport in host tests).
 */

#include <stdint.h>
#include "bharat_telephony_v1.h"

typedef bh_tel_status_t (*bh_mobile_ipc_call_fn)(
    void *ctx,
    const bh_tel_msg_header_t *req_hdr,
    const void *req_payload,
    uint32_t req_len,
    bh_tel_msg_header_t *resp_hdr,
    void *resp_payload,
    uint32_t resp_cap,
    uint32_t *resp_len,
    uint32_t timeout_ms
);

typedef struct bh_mobile_client {
    bh_mobile_ipc_call_fn call_fn;
    void *transport_ctx;
    uint32_t next_seq;
    uint32_t timeout_ms;
    uint8_t connected;
    uint8_t reserved[3];
} bh_mobile_client_t;

void bh_mobile_client_init(bh_mobile_client_t *client,
                           bh_mobile_ipc_call_fn call_fn,
                           void *transport_ctx,
                           uint32_t timeout_ms);

void bh_mobile_client_disconnect(bh_mobile_client_t *client);

bh_tel_status_t bh_mobile_get_modem_info(bh_mobile_client_t *client, bh_modem_info_t *out);
bh_tel_status_t bh_mobile_get_sim_status(bh_mobile_client_t *client, bh_sim_status_t *out);
bh_tel_status_t bh_mobile_unlock_sim(bh_mobile_client_t *client, const char *pin);
bh_tel_status_t bh_mobile_get_reg_status(bh_mobile_client_t *client, bh_reg_status_t *out);
bh_tel_status_t bh_mobile_get_signal(bh_mobile_client_t *client, bh_signal_quality_t *out);
bh_tel_status_t bh_mobile_set_airplane_mode(bh_mobile_client_t *client, uint8_t enabled);
bh_tel_status_t bh_mobile_dial(bh_mobile_client_t *client, const char *number, bh_call_info_t *out);
bh_tel_status_t bh_mobile_answer(bh_mobile_client_t *client, bh_call_info_t *out);
bh_tel_status_t bh_mobile_hangup(bh_mobile_client_t *client, bh_call_info_t *out);
bh_tel_status_t bh_mobile_get_call_state(bh_mobile_client_t *client, bh_call_info_t *out);
bh_tel_status_t bh_mobile_send_sms(bh_mobile_client_t *client, const char *number, const char *text, bh_sms_message_t *out);
bh_tel_status_t bh_mobile_recv_sms(bh_mobile_client_t *client, bh_sms_message_t *out);
bh_tel_status_t bh_mobile_connect_data(bh_mobile_client_t *client, const char *apn, bh_data_session_t *out);
bh_tel_status_t bh_mobile_disconnect_data(bh_mobile_client_t *client, bh_data_session_t *out);
bh_tel_status_t bh_mobile_get_data_session(bh_mobile_client_t *client, bh_data_session_t *out);
bh_tel_status_t bh_mobile_restart_modem(bh_mobile_client_t *client);

#endif /* BHARAT_MOBILE_SDK_H */
