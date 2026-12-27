#ifndef BHARAT_SIM_CELLULAR_SERVICE_H
#define BHARAT_SIM_CELLULAR_SERVICE_H

#include "modem_backend.h"

#define BH_SIM_SMS_INBOX_CAP 8U
#define BH_SIM_DEFAULT_TIMEOUT_MS 1000U

typedef struct bh_sim_modem_state {
    bh_modem_state_t modem_state;
    uint8_t airplane_mode;
    uint32_t restart_count;
    uint32_t command_delay_ms; /* deterministic simulated latency for timeout tests */

    bh_sim_state_t sim_state;
    uint8_t pin_retries;
    uint8_t puk_retries;
    char expected_pin[16]; /* kept internal; never exposed over IPC */

    bh_reg_state_t reg_state;
    bh_rat_t rat;
    uint16_t mcc;
    uint16_t mnc;
    char operator_name[BH_TEL_MAX_OP_LEN];

    bh_signal_quality_t signal;
    bh_call_info_t call;
    uint32_t next_call_id;

    bh_sms_message_t sms_inbox[BH_SIM_SMS_INBOX_CAP];
    uint32_t sms_head;
    uint32_t sms_tail;
    uint32_t sms_count;
    uint32_t next_sms_id;

    bh_data_session_t data;
    uint32_t next_data_id;
} bh_sim_modem_state_t;

typedef struct bh_sim_cellular_service {
    bh_modem_backend_t backend;
    bh_sim_modem_state_t sim_state;
    uint32_t default_timeout_ms;
} bh_sim_cellular_service_t;

const bh_modem_backend_ops_t *bh_modem_sim_backend_ops(void);

bh_tel_status_t bh_sim_cell_init(bh_sim_cellular_service_t *svc,
                                 bh_modem_clock_ms_fn clock_ms,
                                 void *clock_ctx);

/* Synthetic scenario injectors (for QEMU/host testing only) */
void bh_sim_cell_set_sim(bh_sim_cellular_service_t *svc, bh_sim_state_t state, const char *pin);
void bh_sim_cell_set_network(bh_sim_cellular_service_t *svc,
                             bh_reg_state_t reg,
                             bh_rat_t rat,
                             uint16_t mcc,
                             uint16_t mnc,
                             const char *op_name);
void bh_sim_cell_set_signal(bh_sim_cellular_service_t *svc, int32_t rssi_dbm, int32_t rsrp_dbm, int32_t snr_db, uint8_t bars);
void bh_sim_cell_set_command_delay(bh_sim_cellular_service_t *svc, uint32_t delay_ms);
bh_tel_status_t bh_sim_cell_inject_incoming_call(bh_sim_cellular_service_t *svc, const char *number);
bh_tel_status_t bh_sim_cell_advance_outgoing_call(bh_sim_cellular_service_t *svc);
bh_tel_status_t bh_sim_cell_inject_incoming_sms(bh_sim_cellular_service_t *svc, const char *number, const char *text);
void bh_sim_cell_inject_modem_fault(bh_sim_cellular_service_t *svc);

/* Capability-checked IPC message dispatcher */
bh_tel_status_t bh_tel_ipc_dispatch(bh_sim_cellular_service_t *svc,
                                    uint32_t client_caps,
                                    const bh_tel_msg_header_t *req_hdr,
                                    const void *req_payload,
                                    uint32_t req_len,
                                    bh_tel_msg_header_t *resp_hdr,
                                    void *resp_payload,
                                    uint32_t *resp_len);

#endif /* BHARAT_SIM_CELLULAR_SERVICE_H */
