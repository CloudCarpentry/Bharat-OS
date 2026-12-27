#ifndef BHARAT_MODEM_BACKEND_H
#define BHARAT_MODEM_BACKEND_H

#include <stdint.h>
#include "bharat_telephony_v1.h"

#define BH_MODEM_EVENT_QUEUE_CAP 32U

typedef enum bh_modem_event_type {
    BH_MODEM_EVT_NONE = 0,
    BH_MODEM_EVT_SIM_CHANGED = 1,
    BH_MODEM_EVT_REG_CHANGED = 2,
    BH_MODEM_EVT_SIGNAL_CHANGED = 3,
    BH_MODEM_EVT_CALL_CHANGED = 4,
    BH_MODEM_EVT_SMS_RECEIVED = 5,
    BH_MODEM_EVT_DATA_CHANGED = 6,
    BH_MODEM_EVT_MODEM_FAULT = 7,
    BH_MODEM_EVT_MODEM_RECOVERED = 8
} bh_modem_event_type_t;

typedef struct bh_modem_event {
    uint32_t type;
    uint64_t timestamp_ms;
    uint8_t  is_simulated;
    uint8_t  reserved[3];
    uint32_t arg0;
    uint32_t arg1;
} bh_modem_event_t;

typedef uint64_t (*bh_modem_clock_ms_fn)(void *ctx);

typedef struct bh_modem_backend bh_modem_backend_t;

typedef struct bh_modem_backend_ops {
    const char *name;
    uint8_t is_simulated;
    bh_tel_status_t (*init)(bh_modem_backend_t *dev);
    bh_tel_status_t (*restart)(bh_modem_backend_t *dev);
    bh_tel_status_t (*get_info)(bh_modem_backend_t *dev, bh_modem_info_t *out);
    bh_tel_status_t (*get_sim)(bh_modem_backend_t *dev, bh_sim_status_t *out);
    bh_tel_status_t (*unlock_sim)(bh_modem_backend_t *dev, const char *pin, uint32_t timeout_ms);
    bh_tel_status_t (*get_reg)(bh_modem_backend_t *dev, bh_reg_status_t *out);
    bh_tel_status_t (*get_signal)(bh_modem_backend_t *dev, bh_signal_quality_t *out);
    bh_tel_status_t (*set_airplane)(bh_modem_backend_t *dev, uint8_t enabled, uint32_t timeout_ms);
    bh_tel_status_t (*dial)(bh_modem_backend_t *dev, const char *number, uint32_t timeout_ms, bh_call_info_t *out);
    bh_tel_status_t (*answer)(bh_modem_backend_t *dev, uint32_t timeout_ms, bh_call_info_t *out);
    bh_tel_status_t (*hangup)(bh_modem_backend_t *dev, uint32_t timeout_ms, bh_call_info_t *out);
    bh_tel_status_t (*get_call)(bh_modem_backend_t *dev, bh_call_info_t *out);
    bh_tel_status_t (*send_sms)(bh_modem_backend_t *dev, const char *number, const char *text, uint32_t timeout_ms, bh_sms_message_t *out);
    bh_tel_status_t (*pop_sms)(bh_modem_backend_t *dev, bh_sms_message_t *out);
    bh_tel_status_t (*connect_data)(bh_modem_backend_t *dev, const char *apn, uint32_t timeout_ms, bh_data_session_t *out);
    bh_tel_status_t (*disconnect_data)(bh_modem_backend_t *dev, uint32_t timeout_ms, bh_data_session_t *out);
    bh_tel_status_t (*get_data)(bh_modem_backend_t *dev, bh_data_session_t *out);
} bh_modem_backend_ops_t;

struct bh_modem_backend {
    const bh_modem_backend_ops_t *ops;
    bh_modem_clock_ms_fn clock_ms;
    void *clock_ctx;
    void *impl;
    bh_modem_event_t events[BH_MODEM_EVENT_QUEUE_CAP];
    uint32_t evt_head;
    uint32_t evt_tail;
    uint32_t evt_count;
};

void bh_modem_backend_bind(bh_modem_backend_t *dev,
                           const bh_modem_backend_ops_t *ops,
                           void *impl,
                           bh_modem_clock_ms_fn clock_ms,
                           void *clock_ctx);

bh_tel_status_t bh_modem_push_event(bh_modem_backend_t *dev,
                                    bh_modem_event_type_t type,
                                    uint32_t arg0,
                                    uint32_t arg1);

bh_tel_status_t bh_modem_pop_event(bh_modem_backend_t *dev, bh_modem_event_t *out);

/* Validates an AT/QMI-style response frame boundedly; rejects malformed payloads */
bh_tel_status_t bh_modem_validate_response_frame(const char *frame, uint32_t len);

/* Explicitly unsupported physical modem backend (fails closed with BH_TEL_ERR_UNSUPPORTED) */
const bh_modem_backend_ops_t *bh_modem_phys_backend_ops(void);

#endif /* BHARAT_MODEM_BACKEND_H */
