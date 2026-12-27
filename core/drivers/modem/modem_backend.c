#include "modem_backend.h"
#include <stddef.h>
#include <string.h>

static uint64_t read_clock_ms(const bh_modem_backend_t *dev) {
    if (dev && dev->clock_ms) {
        return dev->clock_ms(dev->clock_ctx);
    }
    return 0ULL;
}

void bh_modem_backend_bind(bh_modem_backend_t *dev,
                           const bh_modem_backend_ops_t *ops,
                           void *impl,
                           bh_modem_clock_ms_fn clock_ms,
                           void *clock_ctx) {
    if (!dev) {
        return;
    }
    memset(dev, 0, sizeof(*dev));
    dev->ops = ops;
    dev->impl = impl;
    dev->clock_ms = clock_ms;
    dev->clock_ctx = clock_ctx;
}

bh_tel_status_t bh_modem_push_event(bh_modem_backend_t *dev,
                                    bh_modem_event_type_t type,
                                    uint32_t arg0,
                                    uint32_t arg1) {
    if (!dev || !dev->ops) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    if (dev->evt_count == BH_MODEM_EVENT_QUEUE_CAP) {
        /* Drop oldest event on overflow to keep bounded memory */
        dev->evt_head = (dev->evt_head + 1U) % BH_MODEM_EVENT_QUEUE_CAP;
        dev->evt_count--;
    }
    bh_modem_event_t *slot = &dev->events[dev->evt_tail];
    slot->type = (uint32_t)type;
    slot->timestamp_ms = read_clock_ms(dev);
    slot->is_simulated = dev->ops->is_simulated;
    slot->reserved[0] = 0U;
    slot->reserved[1] = 0U;
    slot->reserved[2] = 0U;
    slot->arg0 = arg0;
    slot->arg1 = arg1;
    dev->evt_tail = (dev->evt_tail + 1U) % BH_MODEM_EVENT_QUEUE_CAP;
    dev->evt_count++;
    return BH_TEL_OK;
}

bh_tel_status_t bh_modem_pop_event(bh_modem_backend_t *dev, bh_modem_event_t *out) {
    if (!dev || !out) {
        return BH_TEL_ERR_INVALID_ARG;
    }
    if (dev->evt_count == 0U) {
        return BH_TEL_ERR_NOT_FOUND;
    }
    *out = dev->events[dev->evt_head];
    dev->evt_head = (dev->evt_head + 1U) % BH_MODEM_EVENT_QUEUE_CAP;
    dev->evt_count--;
    return BH_TEL_OK;
}

bh_tel_status_t bh_modem_validate_response_frame(const char *frame, uint32_t len) {
    if (!frame || len == 0U || len > 256U) {
        return BH_TEL_ERR_MALFORMED;
    }
    uint8_t has_crlf = 0U;
    for (uint32_t i = 0U; i < len; ++i) {
        unsigned char ch = (unsigned char)frame[i];
        if (ch == '\0') {
            return BH_TEL_ERR_MALFORMED;
        }
        if (ch < 0x20U && ch != '\r' && ch != '\n') {
            return BH_TEL_ERR_MALFORMED;
        }
        if (i + 1U < len && frame[i] == '\r' && frame[i + 1U] == '\n') {
            has_crlf = 1U;
        }
    }
    if (!has_crlf) {
        return BH_TEL_ERR_MALFORMED;
    }
    return BH_TEL_OK;
}

/* --- Explicitly unsupported physical modem backend --- */
static bh_tel_status_t phys_unsupported(bh_modem_backend_t *dev) {
    (void)dev;
    return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_get_info(bh_modem_backend_t *dev, bh_modem_info_t *out) {
    (void)dev;
    if (out) {
        memset(out, 0, sizeof(*out));
        out->state = BH_MODEM_STATE_OFFLINE;
        out->is_simulated = 0U;
    }
    return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_get_sim(bh_modem_backend_t *dev, bh_sim_status_t *out) {
    (void)dev; (void)out; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_unlock_sim(bh_modem_backend_t *dev, const char *p, uint32_t t) {
    (void)dev; (void)p; (void)t; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_get_reg(bh_modem_backend_t *dev, bh_reg_status_t *out) {
    (void)dev; (void)out; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_get_signal(bh_modem_backend_t *dev, bh_signal_quality_t *out) {
    (void)dev; (void)out; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_set_airplane(bh_modem_backend_t *dev, uint8_t e, uint32_t t) {
    (void)dev; (void)e; (void)t; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_dial(bh_modem_backend_t *dev, const char *n, uint32_t t, bh_call_info_t *o) {
    (void)dev; (void)n; (void)t; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_call_op(bh_modem_backend_t *dev, uint32_t t, bh_call_info_t *o) {
    (void)dev; (void)t; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_get_call(bh_modem_backend_t *dev, bh_call_info_t *o) {
    (void)dev; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_send_sms(bh_modem_backend_t *dev, const char *n, const char *txt, uint32_t t, bh_sms_message_t *o) {
    (void)dev; (void)n; (void)txt; (void)t; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_pop_sms(bh_modem_backend_t *dev, bh_sms_message_t *o) {
    (void)dev; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_connect_data(bh_modem_backend_t *dev, const char *a, uint32_t t, bh_data_session_t *o) {
    (void)dev; (void)a; (void)t; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_data_op(bh_modem_backend_t *dev, uint32_t t, bh_data_session_t *o) {
    (void)dev; (void)t; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}
static bh_tel_status_t phys_get_data(bh_modem_backend_t *dev, bh_data_session_t *o) {
    (void)dev; (void)o; return BH_TEL_ERR_UNSUPPORTED;
}

static const bh_modem_backend_ops_t g_phys_ops = {
    .name = "physical_unsupported",
    .is_simulated = 0U,
    .init = phys_unsupported,
    .restart = phys_unsupported,
    .get_info = phys_get_info,
    .get_sim = phys_get_sim,
    .unlock_sim = phys_unlock_sim,
    .get_reg = phys_get_reg,
    .get_signal = phys_get_signal,
    .set_airplane = phys_set_airplane,
    .dial = phys_dial,
    .answer = phys_call_op,
    .hangup = phys_call_op,
    .get_call = phys_get_call,
    .send_sms = phys_send_sms,
    .pop_sms = phys_pop_sms,
    .connect_data = phys_connect_data,
    .disconnect_data = phys_data_op,
    .get_data = phys_get_data,
};

const bh_modem_backend_ops_t *bh_modem_phys_backend_ops(void) {
    return &g_phys_ops;
}
