#include "sim_cellular_service.h"
#include <string.h>

static void safe_copy_str(char *dst, uint32_t cap, const char *src) {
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

static bh_tel_status_t check_timeout(const bh_modem_backend_t *dev,
                                     const bh_sim_modem_state_t *st,
                                     uint32_t timeout_ms) {
    if (timeout_ms == 0U) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    uint64_t t0 = dev->clock_ms ? dev->clock_ms(dev->clock_ctx) : 0ULL;
    uint64_t deadline = t0 + (uint64_t)timeout_ms;
    uint64_t t_end = t0 + (uint64_t)st->command_delay_ms;
    if (t_end > deadline) {
        return BH_TEL_ERR_TIMEOUT;
    }
    return BH_TEL_OK;
}

static bh_tel_status_t sim_init(bh_modem_backend_t *dev) {
    if (!dev || !dev->impl) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    memset(st, 0, sizeof(*st));
    st->modem_state = BH_MODEM_STATE_READY;
    st->sim_state = BH_SIM_STATE_ABSENT;
    st->pin_retries = 3U;
    st->puk_retries = 10U;
    safe_copy_str(st->expected_pin, sizeof(st->expected_pin), "1234");
    st->reg_state = BH_REG_STATE_NOT_REGISTERED;
    st->rat = BH_RAT_NONE;
    st->next_call_id = 1U;
    st->next_sms_id = 1U;
    st->next_data_id = 1U;
    return BH_TEL_OK;
}

static bh_tel_status_t sim_restart(bh_modem_backend_t *dev) {
    if (!dev || !dev->impl) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    st->restart_count++;
    st->modem_state = st->airplane_mode ? BH_MODEM_STATE_AIRPLANE : BH_MODEM_STATE_READY;
    memset(&st->call, 0, sizeof(st->call));
    memset(&st->data, 0, sizeof(st->data));
    st->sms_head = 0U;
    st->sms_tail = 0U;
    st->sms_count = 0U;
    (void)bh_modem_push_event(dev, BH_MODEM_EVT_MODEM_RECOVERED, st->restart_count, 0U);
    return BH_TEL_OK;
}

static bh_tel_status_t sim_get_info(bh_modem_backend_t *dev, bh_modem_info_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    const bh_sim_modem_state_t *st = (const bh_sim_modem_state_t *)dev->impl;
    memset(out, 0, sizeof(*out));
    out->state = (uint32_t)st->modem_state;
    out->is_simulated = 1U;
    out->airplane_mode = st->airplane_mode;
    out->restart_count = st->restart_count;
    safe_copy_str(out->backend_name, sizeof(out->backend_name), "sim_modem_v1");
    return BH_TEL_OK;
}

static bh_tel_status_t sim_get_sim(bh_modem_backend_t *dev, bh_sim_status_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    const bh_sim_modem_state_t *st = (const bh_sim_modem_state_t *)dev->impl;
    memset(out, 0, sizeof(*out));
    out->state = (uint32_t)st->sim_state;
    out->is_simulated = 1U;
    out->pin_retries_left = st->pin_retries;
    out->puk_retries_left = st->puk_retries;
    out->slot_id = 0U;
    return BH_TEL_OK;
}

static bh_tel_status_t sim_unlock_sim(bh_modem_backend_t *dev, const char *pin, uint32_t timeout_ms) {
    if (!dev || !dev->impl || !pin) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    if (st->modem_state == BH_MODEM_STATE_FAULT) {
        return BH_TEL_ERR_MODEM_DOWN;
    }
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    if (st->sim_state == BH_SIM_STATE_ABSENT) {
        return BH_TEL_ERR_NO_SIM;
    }
    if (st->sim_state == BH_SIM_STATE_READY) {
        return BH_TEL_OK;
    }
    if (st->sim_state != BH_SIM_STATE_PIN_REQUIRED) {
        return BH_TEL_ERR_SIM_LOCKED;
    }
    if (strcmp(pin, st->expected_pin) == 0) {
        st->sim_state = BH_SIM_STATE_READY;
        st->pin_retries = 3U;
        (void)bh_modem_push_event(dev, BH_MODEM_EVT_SIM_CHANGED, (uint32_t)st->sim_state, 0U);
        return BH_TEL_OK;
    }
    if (st->pin_retries > 0U) {
        st->pin_retries--;
    }
    if (st->pin_retries == 0U) {
        st->sim_state = BH_SIM_STATE_PUK_REQUIRED;
    }
    return BH_TEL_ERR_UNAUTHORIZED;
}

static bh_tel_status_t sim_get_reg(bh_modem_backend_t *dev, bh_reg_status_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    const bh_sim_modem_state_t *st = (const bh_sim_modem_state_t *)dev->impl;
    memset(out, 0, sizeof(*out));
    out->state = (uint32_t)st->reg_state;
    out->rat = (uint32_t)st->rat;
    out->mcc = st->mcc;
    out->mnc = st->mnc;
    out->is_simulated = 1U;
    safe_copy_str(out->operator_name, sizeof(out->operator_name), st->operator_name);
    return BH_TEL_OK;
}

static bh_tel_status_t sim_get_signal(bh_modem_backend_t *dev, bh_signal_quality_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    const bh_sim_modem_state_t *st = (const bh_sim_modem_state_t *)dev->impl;
    *out = st->signal;
    out->is_simulated = 1U;
    return BH_TEL_OK;
}

static bh_tel_status_t sim_set_airplane(bh_modem_backend_t *dev, uint8_t enabled, uint32_t timeout_ms) {
    if (!dev || !dev->impl) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    if (st->modem_state == BH_MODEM_STATE_FAULT) {
        return BH_TEL_ERR_MODEM_DOWN;
    }
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    st->airplane_mode = enabled ? 1U : 0U;
    if (st->airplane_mode) {
        st->modem_state = BH_MODEM_STATE_AIRPLANE;
        st->reg_state = BH_REG_STATE_NOT_REGISTERED;
        st->rat = BH_RAT_NONE;
        st->call.state = BH_CALL_STATE_IDLE;
        st->data.state = BH_DATA_STATE_DISCONNECTED;
        st->data.ipv4_addr = 0U;
        (void)bh_modem_push_event(dev, BH_MODEM_EVT_REG_CHANGED, (uint32_t)st->reg_state, 0U);
        (void)bh_modem_push_event(dev, BH_MODEM_EVT_DATA_CHANGED, (uint32_t)st->data.state, 0U);
    } else {
        st->modem_state = BH_MODEM_STATE_READY;
    }
    return BH_TEL_OK;
}

static bh_tel_status_t check_radio_ready(const bh_sim_modem_state_t *st) {
    if (st->modem_state == BH_MODEM_STATE_FAULT) {
        return BH_TEL_ERR_MODEM_DOWN;
    }
    if (st->airplane_mode || st->modem_state == BH_MODEM_STATE_AIRPLANE) {
        return BH_TEL_ERR_AIRPLANE_MODE;
    }
    if (st->sim_state == BH_SIM_STATE_ABSENT || st->sim_state == BH_SIM_STATE_INSERTED) {
        return BH_TEL_ERR_NO_SIM;
    }
    if (st->sim_state != BH_SIM_STATE_READY) {
        return BH_TEL_ERR_SIM_LOCKED;
    }
    if (st->reg_state != BH_REG_STATE_HOME && st->reg_state != BH_REG_STATE_ROAMING) {
        return BH_TEL_ERR_NO_NETWORK;
    }
    return BH_TEL_OK;
}

static bh_tel_status_t sim_dial(bh_modem_backend_t *dev, const char *number, uint32_t timeout_ms, bh_call_info_t *out) {
    if (!dev || !dev->impl || !number || number[0] == '\0') {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    bh_tel_status_t rdy = check_radio_ready(st);
    if (rdy != BH_TEL_OK) {
        return rdy;
    }
    if (st->call.state != BH_CALL_STATE_IDLE && st->call.state != BH_CALL_STATE_ENDED) {
        return BH_TEL_ERR_BUSY;
    }
    memset(&st->call, 0, sizeof(st->call));
    st->call.call_id = st->next_call_id++;
    st->call.state = BH_CALL_STATE_DIALING;
    st->call.direction = BH_CALL_DIR_OUTGOING;
    st->call.is_simulated = 1U;
    safe_copy_str(st->call.peer_number, sizeof(st->call.peer_number), number);
    if (out) {
        *out = st->call;
    }
    (void)bh_modem_push_event(dev, BH_MODEM_EVT_CALL_CHANGED, st->call.call_id, st->call.state);
    return BH_TEL_OK;
}

static bh_tel_status_t sim_answer(bh_modem_backend_t *dev, uint32_t timeout_ms, bh_call_info_t *out) {
    if (!dev || !dev->impl) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    if (st->call.state != BH_CALL_STATE_RINGING) {
        return BH_TEL_ERR_NOT_FOUND;
    }
    st->call.state = BH_CALL_STATE_ACTIVE;
    if (out) {
        *out = st->call;
    }
    (void)bh_modem_push_event(dev, BH_MODEM_EVT_CALL_CHANGED, st->call.call_id, st->call.state);
    return BH_TEL_OK;
}

static bh_tel_status_t sim_hangup(bh_modem_backend_t *dev, uint32_t timeout_ms, bh_call_info_t *out) {
    if (!dev || !dev->impl) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    if (st->call.state == BH_CALL_STATE_IDLE) {
        return BH_TEL_ERR_NOT_FOUND;
    }
    st->call.state = BH_CALL_STATE_ENDED;
    if (out) {
        *out = st->call;
    }
    (void)bh_modem_push_event(dev, BH_MODEM_EVT_CALL_CHANGED, st->call.call_id, st->call.state);
    st->call.state = BH_CALL_STATE_IDLE;
    return BH_TEL_OK;
}

static bh_tel_status_t sim_get_call(bh_modem_backend_t *dev, bh_call_info_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    const bh_sim_modem_state_t *st = (const bh_sim_modem_state_t *)dev->impl;
    *out = st->call;
    out->is_simulated = 1U;
    return BH_TEL_OK;
}

static bh_tel_status_t sim_send_sms(bh_modem_backend_t *dev,
                                    const char *number,
                                    const char *text,
                                    uint32_t timeout_ms,
                                    bh_sms_message_t *out) {
    if (!dev || !dev->impl || !number || !text || number[0] == '\0') {
        return BH_TEL_ERR_INVALID_ARG;
    }
    size_t len = strlen(text);
    if (len == 0U || len >= BH_TEL_MAX_SMS_LEN) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    bh_tel_status_t rdy = check_radio_ready(st);
    if (rdy != BH_TEL_OK) {
        return rdy;
    }
    bh_sms_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_id = st->next_sms_id++;
    msg.state = BH_SMS_STATE_SENT;
    msg.text_len = (uint16_t)len;
    msg.is_simulated = 1U;
    safe_copy_str(msg.peer_number, sizeof(msg.peer_number), number);
    safe_copy_str(msg.text, sizeof(msg.text), text);
    if (out) {
        *out = msg;
    }
    return BH_TEL_OK;
}

static bh_tel_status_t sim_pop_sms(bh_modem_backend_t *dev, bh_sms_message_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    if (st->sms_count == 0U) {
        return BH_TEL_ERR_NOT_FOUND;
    }
    *out = st->sms_inbox[st->sms_head];
    st->sms_head = (st->sms_head + 1U) % BH_SIM_SMS_INBOX_CAP;
    st->sms_count--;
    return BH_TEL_OK;
}

static bh_tel_status_t sim_connect_data(bh_modem_backend_t *dev,
                                        const char *apn,
                                        uint32_t timeout_ms,
                                        bh_data_session_t *out) {
    if (!dev || !dev->impl || !apn || apn[0] == '\0') {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    bh_tel_status_t rdy = check_radio_ready(st);
    if (rdy != BH_TEL_OK) {
        return rdy;
    }
    memset(&st->data, 0, sizeof(st->data));
    st->data.session_id = st->next_data_id++;
    st->data.state = BH_DATA_STATE_CONNECTED;
    st->data.ipv4_addr = 0x0A2A0002U; /* 10.42.0.2 simulated RFC1918 */
    st->data.is_simulated = 1U;
    safe_copy_str(st->data.apn, sizeof(st->data.apn), apn);
    if (out) {
        *out = st->data;
    }
    (void)bh_modem_push_event(dev, BH_MODEM_EVT_DATA_CHANGED, st->data.session_id, st->data.state);
    return BH_TEL_OK;
}

static bh_tel_status_t sim_disconnect_data(bh_modem_backend_t *dev,
                                           uint32_t timeout_ms,
                                           bh_data_session_t *out) {
    if (!dev || !dev->impl) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = (bh_sim_modem_state_t *)dev->impl;
    bh_tel_status_t ts = check_timeout(dev, st, timeout_ms);
    if (ts != BH_TEL_OK) {
        return ts;
    }
    st->data.state = BH_DATA_STATE_DISCONNECTED;
    st->data.ipv4_addr = 0U;
    st->data.is_simulated = 1U;
    if (out) {
        *out = st->data;
    }
    (void)bh_modem_push_event(dev, BH_MODEM_EVT_DATA_CHANGED, st->data.session_id, st->data.state);
    return BH_TEL_OK;
}

static bh_tel_status_t sim_get_data(bh_modem_backend_t *dev, bh_data_session_t *out) {
    if (!dev || !dev->impl || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    const bh_sim_modem_state_t *st = (const bh_sim_modem_state_t *)dev->impl;
    *out = st->data;
    out->is_simulated = 1U;
    return BH_TEL_OK;
}

static const bh_modem_backend_ops_t g_sim_ops = {
    .name = "sim_modem_v1",
    .is_simulated = 1U,
    .init = sim_init,
    .restart = sim_restart,
    .get_info = sim_get_info,
    .get_sim = sim_get_sim,
    .unlock_sim = sim_unlock_sim,
    .get_reg = sim_get_reg,
    .get_signal = sim_get_signal,
    .set_airplane = sim_set_airplane,
    .dial = sim_dial,
    .answer = sim_answer,
    .hangup = sim_hangup,
    .get_call = sim_get_call,
    .send_sms = sim_send_sms,
    .pop_sms = sim_pop_sms,
    .connect_data = sim_connect_data,
    .disconnect_data = sim_disconnect_data,
    .get_data = sim_get_data,
};

const bh_modem_backend_ops_t *bh_modem_sim_backend_ops(void) {
    return &g_sim_ops;
}

bh_tel_status_t bh_sim_cell_init(bh_sim_cellular_service_t *svc,
                                 bh_modem_clock_ms_fn clock_ms,
                                 void *clock_ctx) {
    if (!svc) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    memset(svc, 0, sizeof(*svc));
    svc->default_timeout_ms = BH_SIM_DEFAULT_TIMEOUT_MS;
    bh_modem_backend_bind(&svc->backend, &g_sim_ops, &svc->sim_state, clock_ms, clock_ctx);
    return svc->backend.ops->init(&svc->backend);
}

void bh_sim_cell_set_sim(bh_sim_cellular_service_t *svc, bh_sim_state_t state, const char *pin) {
    if (!svc) {
        return;
    }
    svc->sim_state.sim_state = state;
    if (pin && pin[0] != '\0') {
        safe_copy_str(svc->sim_state.expected_pin, sizeof(svc->sim_state.expected_pin), pin);
    }
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_SIM_CHANGED, (uint32_t)state, 0U);
}

void bh_sim_cell_set_network(bh_sim_cellular_service_t *svc,
                             bh_reg_state_t reg,
                             bh_rat_t rat,
                             uint16_t mcc,
                             uint16_t mnc,
                             const char *op_name) {
    if (!svc) {
        return;
    }
    svc->sim_state.reg_state = reg;
    svc->sim_state.rat = rat;
    svc->sim_state.mcc = mcc;
    svc->sim_state.mnc = mnc;
    safe_copy_str(svc->sim_state.operator_name, sizeof(svc->sim_state.operator_name), op_name);
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_REG_CHANGED, (uint32_t)reg, (uint32_t)rat);
}

void bh_sim_cell_set_signal(bh_sim_cellular_service_t *svc,
                            int32_t rssi_dbm,
                            int32_t rsrp_dbm,
                            int32_t snr_db,
                            uint8_t bars) {
    if (!svc) {
        return;
    }
    svc->sim_state.signal.rssi_dbm = rssi_dbm;
    svc->sim_state.signal.rsrp_dbm = rsrp_dbm;
    svc->sim_state.signal.snr_db = snr_db;
    svc->sim_state.signal.bars = bars > 4U ? 4U : bars;
    svc->sim_state.signal.is_simulated = 1U;
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_SIGNAL_CHANGED, svc->sim_state.signal.bars, 0U);
}

void bh_sim_cell_set_command_delay(bh_sim_cellular_service_t *svc, uint32_t delay_ms) {
    if (svc) {
        svc->sim_state.command_delay_ms = delay_ms;
    }
}

bh_tel_status_t bh_sim_cell_inject_incoming_call(bh_sim_cellular_service_t *svc, const char *number) {
    if (!svc || !number || number[0] == '\0') {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_tel_status_t rdy = check_radio_ready(&svc->sim_state);
    if (rdy != BH_TEL_OK) {
        return rdy;
    }
    if (svc->sim_state.call.state != BH_CALL_STATE_IDLE) {
        return BH_TEL_ERR_BUSY;
    }
    memset(&svc->sim_state.call, 0, sizeof(svc->sim_state.call));
    svc->sim_state.call.call_id = svc->sim_state.next_call_id++;
    svc->sim_state.call.state = BH_CALL_STATE_RINGING;
    svc->sim_state.call.direction = BH_CALL_DIR_INCOMING;
    svc->sim_state.call.is_simulated = 1U;
    safe_copy_str(svc->sim_state.call.peer_number, sizeof(svc->sim_state.call.peer_number), number);
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_CALL_CHANGED, svc->sim_state.call.call_id, BH_CALL_STATE_RINGING);
    return BH_TEL_OK;
}

bh_tel_status_t bh_sim_cell_advance_outgoing_call(bh_sim_cellular_service_t *svc) {
    if (!svc) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    if (svc->sim_state.call.state != BH_CALL_STATE_DIALING) {
        return BH_TEL_ERR_NOT_FOUND;
    }
    svc->sim_state.call.state = BH_CALL_STATE_ACTIVE;
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_CALL_CHANGED, svc->sim_state.call.call_id, BH_CALL_STATE_ACTIVE);
    return BH_TEL_OK;
}

bh_tel_status_t bh_sim_cell_inject_incoming_sms(bh_sim_cellular_service_t *svc, const char *number, const char *text) {
    if (!svc || !number || !text) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_tel_status_t rdy = check_radio_ready(&svc->sim_state);
    if (rdy != BH_TEL_OK) {
        return rdy;
    }
    size_t len = strlen(text);
    if (len == 0U || len >= BH_TEL_MAX_SMS_LEN) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    bh_sim_modem_state_t *st = &svc->sim_state;
    if (st->sms_count == BH_SIM_SMS_INBOX_CAP) {
        st->sms_head = (st->sms_head + 1U) % BH_SIM_SMS_INBOX_CAP;
        st->sms_count--;
    }
    bh_sms_message_t *slot = &st->sms_inbox[st->sms_tail];
    memset(slot, 0, sizeof(*slot));
    slot->msg_id = st->next_sms_id++;
    slot->state = BH_SMS_STATE_RECEIVED;
    slot->text_len = (uint16_t)len;
    slot->is_simulated = 1U;
    safe_copy_str(slot->peer_number, sizeof(slot->peer_number), number);
    safe_copy_str(slot->text, sizeof(slot->text), text);
    st->sms_tail = (st->sms_tail + 1U) % BH_SIM_SMS_INBOX_CAP;
    st->sms_count++;
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_SMS_RECEIVED, slot->msg_id, 0U);
    return BH_TEL_OK;
}

void bh_sim_cell_inject_modem_fault(bh_sim_cellular_service_t *svc) {
    if (!svc) {
        return;
    }
    svc->sim_state.modem_state = BH_MODEM_STATE_FAULT;
    svc->sim_state.call.state = BH_CALL_STATE_IDLE;
    svc->sim_state.data.state = BH_DATA_STATE_DISCONNECTED;
    (void)bh_modem_push_event(&svc->backend, BH_MODEM_EVT_MODEM_FAULT, 0U, 0U);
}

static uint32_t required_cap_for_opcode(uint32_t opcode) {
    switch (opcode) {
        case BH_TEL_OP_GET_MODEM_INFO:
        case BH_TEL_OP_GET_SIM_STATUS:
        case BH_TEL_OP_GET_REG_STATUS:
        case BH_TEL_OP_GET_SIGNAL:
        case BH_TEL_OP_GET_CALL_STATE:
        case BH_TEL_OP_GET_DATA_SESSION:
            return BH_TEL_CAP_READ_STATE;
        case BH_TEL_OP_UNLOCK_SIM:
            return BH_TEL_CAP_SIM_ADMIN;
        case BH_TEL_OP_SET_AIRPLANE_MODE:
        case BH_TEL_OP_RESTART_MODEM:
            return BH_TEL_CAP_RADIO_POWER;
        case BH_TEL_OP_DIAL_CALL:
        case BH_TEL_OP_ANSWER_CALL:
        case BH_TEL_OP_HANGUP_CALL:
            return BH_TEL_CAP_CALL_CONTROL;
        case BH_TEL_OP_SEND_SMS:
            return BH_TEL_CAP_SMS_SEND;
        case BH_TEL_OP_RECV_SMS:
            return BH_TEL_CAP_SMS_READ;
        case BH_TEL_OP_CONNECT_DATA:
        case BH_TEL_OP_DISCONNECT_DATA:
            return BH_TEL_CAP_DATA_CONTROL;
        default:
            return 0U;
    }
}

bh_tel_status_t bh_tel_ipc_dispatch(bh_sim_cellular_service_t *svc,
                                    uint32_t client_caps,
                                    const bh_tel_msg_header_t *req_hdr,
                                    const void *req_payload,
                                    uint32_t req_len,
                                    bh_tel_msg_header_t *resp_hdr,
                                    void *resp_payload,
                                    uint32_t *resp_len) {
    if (!svc || !req_hdr || !resp_hdr || !resp_len) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    memset(resp_hdr, 0, sizeof(*resp_hdr));
    resp_hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
    resp_hdr->opcode = req_hdr->opcode;
    resp_hdr->seq_id = req_hdr->seq_id;
    *resp_len = 0U;

    if (req_hdr->abi_version != BH_TELEPHONY_ABI_VERSION || req_hdr->payload_bytes != req_len) {
        resp_hdr->status = BH_TEL_ERR_INVALID_ARG;
        return BH_TEL_ERR_INVALID_ARG;
    }

    uint32_t req_cap = required_cap_for_opcode(req_hdr->opcode);
    if (req_cap == 0U) {
        resp_hdr->status = BH_TEL_ERR_UNSUPPORTED;
        return BH_TEL_ERR_UNSUPPORTED;
    }
    if ((client_caps & req_cap) != req_cap) {
        resp_hdr->status = BH_TEL_ERR_UNAUTHORIZED;
        return BH_TEL_ERR_UNAUTHORIZED;
    }

    const bh_modem_backend_ops_t *ops = svc->backend.ops;
    bh_tel_status_t st = BH_TEL_ERR_UNSUPPORTED;
    uint32_t out_bytes = 0U;

    switch (req_hdr->opcode) {
        case BH_TEL_OP_GET_MODEM_INFO:
            if (resp_payload) {
                st = ops->get_info(&svc->backend, (bh_modem_info_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_modem_info_t) : 0U;
            }
            break;
        case BH_TEL_OP_GET_SIM_STATUS:
            if (resp_payload) {
                st = ops->get_sim(&svc->backend, (bh_sim_status_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_sim_status_t) : 0U;
            }
            break;
        case BH_TEL_OP_UNLOCK_SIM:
            if (req_payload && req_len > 0U && req_len <= 16U) {
                char pin_buf[17];
                memcpy(pin_buf, req_payload, req_len);
                pin_buf[req_len] = '\0';
                st = ops->unlock_sim(&svc->backend, pin_buf, svc->default_timeout_ms);
            } else {
                st = BH_TEL_ERR_INVALID_ARG;
            }
            break;
        case BH_TEL_OP_GET_REG_STATUS:
            if (resp_payload) {
                st = ops->get_reg(&svc->backend, (bh_reg_status_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_reg_status_t) : 0U;
            }
            break;
        case BH_TEL_OP_GET_SIGNAL:
            if (resp_payload) {
                st = ops->get_signal(&svc->backend, (bh_signal_quality_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_signal_quality_t) : 0U;
            }
            break;
        case BH_TEL_OP_SET_AIRPLANE_MODE:
            if (req_payload && req_len == sizeof(uint8_t)) {
                st = ops->set_airplane(&svc->backend, *(const uint8_t *)req_payload, svc->default_timeout_ms);
            } else {
                st = BH_TEL_ERR_INVALID_ARG;
            }
            break;
        case BH_TEL_OP_DIAL_CALL:
            if (req_payload && req_len > 0U && req_len <= BH_TEL_MAX_NUMBER_LEN && resp_payload) {
                char num_buf[BH_TEL_MAX_NUMBER_LEN + 1U];
                memcpy(num_buf, req_payload, req_len);
                num_buf[req_len] = '\0';
                st = ops->dial(&svc->backend, num_buf, svc->default_timeout_ms, (bh_call_info_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_call_info_t) : 0U;
            } else {
                st = BH_TEL_ERR_INVALID_ARG;
            }
            break;
        case BH_TEL_OP_ANSWER_CALL:
            if (resp_payload) {
                st = ops->answer(&svc->backend, svc->default_timeout_ms, (bh_call_info_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_call_info_t) : 0U;
            }
            break;
        case BH_TEL_OP_HANGUP_CALL:
            if (resp_payload) {
                st = ops->hangup(&svc->backend, svc->default_timeout_ms, (bh_call_info_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_call_info_t) : 0U;
            }
            break;
        case BH_TEL_OP_GET_CALL_STATE:
            if (resp_payload) {
                st = ops->get_call(&svc->backend, (bh_call_info_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_call_info_t) : 0U;
            }
            break;
        case BH_TEL_OP_SEND_SMS:
            if (req_payload && req_len == sizeof(bh_sms_message_t) && resp_payload) {
                const bh_sms_message_t *in_sms = (const bh_sms_message_t *)req_payload;
                char num_buf[BH_TEL_MAX_NUMBER_LEN + 1U];
                char txt_buf[BH_TEL_MAX_SMS_LEN + 1U];
                safe_copy_str(num_buf, sizeof(num_buf), in_sms->peer_number);
                safe_copy_str(txt_buf, sizeof(txt_buf), in_sms->text);
                st = ops->send_sms(&svc->backend, num_buf, txt_buf, svc->default_timeout_ms, (bh_sms_message_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_sms_message_t) : 0U;
            } else {
                st = BH_TEL_ERR_INVALID_ARG;
            }
            break;
        case BH_TEL_OP_RECV_SMS:
            if (resp_payload) {
                st = ops->pop_sms(&svc->backend, (bh_sms_message_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_sms_message_t) : 0U;
            }
            break;
        case BH_TEL_OP_CONNECT_DATA:
            if (req_payload && req_len > 0U && req_len <= BH_TEL_MAX_APN_LEN && resp_payload) {
                char apn_buf[BH_TEL_MAX_APN_LEN + 1U];
                memcpy(apn_buf, req_payload, req_len);
                apn_buf[req_len] = '\0';
                st = ops->connect_data(&svc->backend, apn_buf, svc->default_timeout_ms, (bh_data_session_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_data_session_t) : 0U;
            } else {
                st = BH_TEL_ERR_INVALID_ARG;
            }
            break;
        case BH_TEL_OP_DISCONNECT_DATA:
            if (resp_payload) {
                st = ops->disconnect_data(&svc->backend, svc->default_timeout_ms, (bh_data_session_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_data_session_t) : 0U;
            }
            break;
        case BH_TEL_OP_GET_DATA_SESSION:
            if (resp_payload) {
                st = ops->get_data(&svc->backend, (bh_data_session_t *)resp_payload);
                out_bytes = (st == BH_TEL_OK) ? (uint32_t)sizeof(bh_data_session_t) : 0U;
            }
            break;
        case BH_TEL_OP_RESTART_MODEM:
            st = ops->restart(&svc->backend);
            break;
        default:
            st = BH_TEL_ERR_UNSUPPORTED;
            break;
    }

    resp_hdr->status = (int32_t)st;
    resp_hdr->payload_bytes = out_bytes;
    *resp_len = out_bytes;
    return st;
}
