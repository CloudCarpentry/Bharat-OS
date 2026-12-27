#include "bharat_mobile_sdk.h"
#include <string.h>

static void safe_copy(char *dst, uint32_t cap, const char *src) {
    if (!dst || cap == 0U) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    uint32_t i = 0U;
    while (i + 1U < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

void bh_mobile_client_init(bh_mobile_client_t *client,
                           bh_mobile_ipc_call_fn call_fn,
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
    client->connected = (call_fn != NULL) ? 1U : 0U;
}

void bh_mobile_client_disconnect(bh_mobile_client_t *client) {
    if (!client) {
        return;
    }
    client->connected = 0U;
    client->call_fn = NULL;
    client->transport_ctx = NULL;
}

static bh_tel_status_t invoke_rpc(bh_mobile_client_t *client,
                                  uint32_t opcode,
                                  const void *req_payload,
                                  uint32_t req_len,
                                  void *resp_payload,
                                  uint32_t resp_cap,
                                  uint32_t expected_resp_len) {
    if (!client || !client->connected || !client->call_fn) {
        return BH_TEL_ERR_MODEM_DOWN;
    }
    bh_tel_msg_header_t req, resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.abi_version = BH_TELEPHONY_ABI_VERSION;
    req.opcode = opcode;
    req.payload_bytes = req_len;
    req.seq_id = client->next_seq++;

    uint32_t actual_len = 0U;
    bh_tel_status_t st = client->call_fn(
        client->transport_ctx, &req, req_payload, req_len,
        &resp, resp_payload, resp_cap, &actual_len, client->timeout_ms
    );
    if (st != BH_TEL_OK) {
        return st;
    }
    if (resp.abi_version != BH_TELEPHONY_ABI_VERSION || resp.seq_id != req.seq_id) {
        return BH_TEL_ERR_MALFORMED;
    }
    if (resp.status != BH_TEL_OK) {
        return (bh_tel_status_t)resp.status;
    }
    if (expected_resp_len > 0U && actual_len != expected_resp_len) {
        return BH_TEL_ERR_MALFORMED;
    }
    return BH_TEL_OK;
}

bh_tel_status_t bh_mobile_get_modem_info(bh_mobile_client_t *client, bh_modem_info_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_GET_MODEM_INFO, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_get_sim_status(bh_mobile_client_t *client, bh_sim_status_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_GET_SIM_STATUS, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_unlock_sim(bh_mobile_client_t *client, const char *pin) {
    if (!pin || pin[0] == '\0') return BH_TEL_ERR_INVALID_ARG;
    size_t len = strlen(pin);
    if (len > 16U) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_UNLOCK_SIM, pin, (uint32_t)len, NULL, 0U, 0U);
}

bh_tel_status_t bh_mobile_get_reg_status(bh_mobile_client_t *client, bh_reg_status_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_GET_REG_STATUS, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_get_signal(bh_mobile_client_t *client, bh_signal_quality_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_GET_SIGNAL, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_set_airplane_mode(bh_mobile_client_t *client, uint8_t enabled) {
    uint8_t flag = enabled ? 1U : 0U;
    return invoke_rpc(client, BH_TEL_OP_SET_AIRPLANE_MODE, &flag, sizeof(flag), NULL, 0U, 0U);
}

bh_tel_status_t bh_mobile_dial(bh_mobile_client_t *client, const char *number, bh_call_info_t *out) {
    if (!number || number[0] == '\0' || !out) return BH_TEL_ERR_INVALID_ARG;
    size_t len = strlen(number);
    if (len > BH_TEL_MAX_NUMBER_LEN) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_DIAL_CALL, number, (uint32_t)len, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_answer(bh_mobile_client_t *client, bh_call_info_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_ANSWER_CALL, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_hangup(bh_mobile_client_t *client, bh_call_info_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_HANGUP_CALL, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_get_call_state(bh_mobile_client_t *client, bh_call_info_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_GET_CALL_STATE, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_send_sms(bh_mobile_client_t *client, const char *number, const char *text, bh_sms_message_t *out) {
    if (!number || !text || !out) return BH_TEL_ERR_INVALID_ARG;
    size_t tlen = strlen(text);
    if (number[0] == '\0' || tlen == 0U || tlen >= BH_TEL_MAX_SMS_LEN) return BH_TEL_ERR_INVALID_ARG;
    bh_sms_message_t req_sms;
    memset(&req_sms, 0, sizeof(req_sms));
    req_sms.text_len = (uint16_t)tlen;
    safe_copy(req_sms.peer_number, sizeof(req_sms.peer_number), number);
    safe_copy(req_sms.text, sizeof(req_sms.text), text);
    return invoke_rpc(client, BH_TEL_OP_SEND_SMS, &req_sms, sizeof(req_sms), out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_recv_sms(bh_mobile_client_t *client, bh_sms_message_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_RECV_SMS, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_connect_data(bh_mobile_client_t *client, const char *apn, bh_data_session_t *out) {
    if (!apn || apn[0] == '\0' || !out) return BH_TEL_ERR_INVALID_ARG;
    size_t len = strlen(apn);
    if (len > BH_TEL_MAX_APN_LEN) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_CONNECT_DATA, apn, (uint32_t)len, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_disconnect_data(bh_mobile_client_t *client, bh_data_session_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_DISCONNECT_DATA, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_get_data_session(bh_mobile_client_t *client, bh_data_session_t *out) {
    if (!out) return BH_TEL_ERR_INVALID_ARG;
    return invoke_rpc(client, BH_TEL_OP_GET_DATA_SESSION, NULL, 0U, out, sizeof(*out), sizeof(*out));
}

bh_tel_status_t bh_mobile_restart_modem(bh_mobile_client_t *client) {
    return invoke_rpc(client, BH_TEL_OP_RESTART_MODEM, NULL, 0U, NULL, 0U, 0U);
}
