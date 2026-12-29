#include "automotive_demo/multi_ecu.h"

#include <string.h>

static bh_status_t isotp_tx_via_can_client(const can_frame_t *frame, void *context) {
    bh_ev_diag_ecu_t *ecu = (bh_ev_diag_ecu_t *)context;
    if (!ecu || !frame) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    can_frame_t tx = *frame;
    tx.controller_id = ecu->client.controller_id;
    return bh_can_client_send(&ecu->client, &tx, BH_CAN_TX_PRIORITY_CRITICAL, 50U);
}

static bh_status_t read_did_vin(uint16_t did,
                                void *context,
                                uint8_t *output,
                                uint16_t output_capacity,
                                uint16_t *output_length) {
    (void)did;
    (void)context;
    static const char kSimVin[] = "BHARAT-SIM-EV-001"; /* 17 bytes -> multi-frame ISO-TP */
    const uint16_t len = (uint16_t)(sizeof(kSimVin) - 1U);
    if (!output || !output_length || output_capacity < len) {
        return BH_ERR_BUFFER_FULL;
    }
    memcpy(output, kSimVin, len);
    *output_length = len;
    return BH_OK;
}

typedef struct {
    const bh_ev_battery_ecu_t *battery;
    const bh_ev_thermal_ecu_t *thermal;
} diag_health_ctx_t;

static diag_health_ctx_t g_diag_health_ctx;

static bh_status_t read_did_sim_health(uint16_t did,
                                       void *context,
                                       uint8_t *output,
                                       uint16_t output_capacity,
                                       uint16_t *output_length) {
    (void)did;
    const diag_health_ctx_t *ctx = (const diag_health_ctx_t *)context;
    if (!output || !output_length || output_capacity < 4U) {
        return BH_ERR_BUFFER_FULL;
    }
    output[0] = (ctx && ctx->battery) ? ctx->battery->soc_pct : 0U;
    output[1] = (ctx && ctx->battery) ? ctx->battery->diag_status : 0U;
    output[2] = (ctx && ctx->thermal) ? ctx->thermal->over_temp_diag_event : 0U;
    output[3] = 0x5AU; /* Simulated read-only marker */
    *output_length = 4U;
    return BH_OK;
}

bh_status_t bh_ev_diag_ecu_init(bh_ev_diag_ecu_t *ecu,
                                const bh_can_transport_ops_t *transport,
                                void *transport_ctx,
                                uint8_t controller_id,
                                const bh_ev_battery_ecu_t *battery,
                                const bh_ev_thermal_ecu_t *thermal) {
    if (!ecu) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    memset(ecu, 0, sizeof(*ecu));

    bh_status_t st = bh_can_client_init(&ecu->client, transport, transport_ctx,
                                        ecu->rx_ring, BH_EV_ECU_RX_RING_CAP, 100U);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_connect(&ecu->client);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_register(&ecu->client);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_select_controller(&ecu->client, controller_id);
    if (st != BH_OK) {
        return st;
    }

    can_filter_t f_req = { .id = BH_EV_CAN_ID_UDS_REQ, .mask = 0x7FFU };
    can_filter_t f_rsp = { .id = BH_EV_CAN_ID_UDS_RSP, .mask = 0x7FFU };
    (void)bh_can_client_subscribe(&ecu->client, &f_req);
    (void)bh_can_client_subscribe(&ecu->client, &f_rsp);

    bh_isotp_config_t resp_cfg = {
        .tx_can_id = BH_EV_CAN_ID_UDS_RSP,
        .rx_can_id = BH_EV_CAN_ID_UDS_REQ,
        .tx_is_extended = false,
        .rx_is_extended = false,
        .block_size = 0U,
        .stmin_us = 0U,
        .rx_timeout_us = 100000U,
        .tx_timeout_us = 100000U,
        .max_wait_frames = 4U,
        .max_message_length = BH_EV_ISOTP_BUF_CAP,
        .transmit = isotp_tx_via_can_client,
        .transmit_context = ecu,
    };
    st = bh_isotp_init(&ecu->isotp_responder, &resp_cfg,
                       ecu->responder_rx_buf, BH_EV_ISOTP_BUF_CAP);
    if (st != BH_OK) {
        return st;
    }

    bh_isotp_config_t req_cfg = resp_cfg;
    req_cfg.tx_can_id = BH_EV_CAN_ID_UDS_REQ;
    req_cfg.rx_can_id = BH_EV_CAN_ID_UDS_RSP;
    st = bh_isotp_init(&ecu->isotp_requester, &req_cfg,
                       ecu->requester_rx_buf, BH_EV_ISOTP_BUF_CAP);
    if (st != BH_OK) {
        return st;
    }

    g_diag_health_ctx.battery = battery;
    g_diag_health_ctx.thermal = thermal;

    (void)bh_uds_did_registry_init(&ecu->did_registry, ecu->did_entries, BH_EV_DIAG_MAX_DIDS);
    bh_uds_did_t did_vin = {
        .did = 0xF190U,
        .max_response_length = 32U,
        .read = read_did_vin,
        .context = NULL,
    };
    bh_uds_did_t did_health = {
        .did = 0xD001U,
        .max_response_length = 8U,
        .read = read_did_sim_health,
        .context = &g_diag_health_ctx,
    };
    (void)bh_uds_did_registry_register(&ecu->did_registry, &did_vin);
    (void)bh_uds_did_registry_register(&ecu->did_registry, &did_health);

    (void)bh_uds_dtc_registry_init(&ecu->dtc_registry, ecu->dtc_entries, BH_EV_DIAG_MAX_DTCS);
    bh_uds_dtc_t sim_dtc = {
        .dtc_identifier = 0x0A1200U,
        .status = 0x08U, /* Simulated confirmed/test-failed warning */
    };
    (void)bh_uds_dtc_registry_add(&ecu->dtc_registry, &sim_dtc);

    st = bh_uds_context_init(&ecu->uds, &ecu->did_registry, &ecu->dtc_registry);
    if (st != BH_OK) {
        return st;
    }

    ecu->online = true;
    return BH_OK;
}

bh_status_t bh_ev_diag_ecu_on_rx_frame(bh_ev_diag_ecu_t *ecu,
                                       const can_frame_t *frame,
                                       uint64_t now_us) {
    if (!ecu || !frame) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (frame->id == BH_EV_CAN_ID_UDS_REQ) {
        if (!ecu->online) {
            return BH_OK; /* Simulated offline ECU ignores request -> triggers timeout */
        }
        bh_status_t st = bh_isotp_rx_feed(&ecu->isotp_responder, frame, now_us);
        if (st == BH_OK && ecu->isotp_responder.rx_complete) {
            uint32_t uds_rsp_len = 0U;
            bh_uds_error_t uds_err = BH_UDS_ERROR_NONE;
            bh_status_t dst = bh_uds_dispatch(&ecu->uds,
                                              ecu->responder_rx_buf,
                                              ecu->isotp_responder.rx_length,
                                              ecu->responder_tx_buf,
                                              sizeof(ecu->responder_tx_buf),
                                              &uds_rsp_len,
                                              &uds_err);
            bh_isotp_reset(&ecu->isotp_responder);
            if (dst == BH_OK && uds_rsp_len > 0U) {
                return bh_isotp_tx_send(&ecu->isotp_responder,
                                        ecu->responder_tx_buf,
                                        uds_rsp_len,
                                        now_us);
            }
        }
        return st;
    }
    if (frame->id == BH_EV_CAN_ID_UDS_RSP) {
        return bh_isotp_rx_feed(&ecu->isotp_requester, frame, now_us);
    }
    return BH_OK;
}

bh_status_t bh_ev_diag_ecu_poll(bh_ev_diag_ecu_t *ecu, uint64_t now_us) {
    if (!ecu) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    can_frame_t frame;
    uint64_t ts_us = 0U;
    while (bh_can_client_recv(&ecu->client, &frame, &ts_us) == BH_OK) {
        (void)bh_ev_diag_ecu_on_rx_frame(ecu, &frame, now_us);
    }
    (void)bh_isotp_tx_poll(&ecu->isotp_requester, now_us);
    (void)bh_isotp_tx_poll(&ecu->isotp_responder, now_us);
    (void)bh_isotp_rx_poll(&ecu->isotp_requester, now_us);
    (void)bh_isotp_rx_poll(&ecu->isotp_responder, now_us);
    return BH_OK;
}

static bh_status_t run_uds_query(bh_ev_diag_ecu_t *ecu,
                                 const uint8_t *req_bytes,
                                 uint32_t req_len,
                                 uint64_t now_us,
                                 uint32_t max_steps) {
    if (!ecu || !req_bytes || req_len == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    bh_isotp_reset(&ecu->isotp_requester);
    ecu->last_response_len = 0U;
    ecu->last_nrc = 0U;
    ecu->requests_sent++;

    bh_status_t st = bh_isotp_tx_send(&ecu->isotp_requester, req_bytes, req_len, now_us);
    if (st != BH_OK) {
        return st;
    }

    uint64_t t = now_us;
    for (uint32_t step = 0U; step < max_steps; step++) {
        (void)bh_ev_diag_ecu_poll(ecu, t);
        if (ecu->isotp_requester.rx_complete) {
            uint32_t copy_len = ecu->isotp_requester.rx_length;
            if (copy_len > BH_EV_ISOTP_BUF_CAP) {
                copy_len = BH_EV_ISOTP_BUF_CAP;
            }
            memcpy(ecu->last_response, ecu->requester_rx_buf, copy_len);
            ecu->last_response_len = copy_len;
            if (copy_len >= 3U && ecu->last_response[0] == 0x7FU) {
                ecu->last_nrc = ecu->last_response[2];
                ecu->negative_responses++;
            } else {
                ecu->responses_ok++;
            }
            return BH_OK;
        }
        t += 1000U;
    }

    ecu->timeouts++;
    return BH_ERR_TIMEOUT;
}

bh_status_t bh_ev_diag_ecu_query_did(bh_ev_diag_ecu_t *ecu,
                                     uint16_t did,
                                     uint64_t now_us,
                                     uint32_t max_steps) {
    uint8_t req[3] = {
        BH_UDS_SID_READ_DATA_BY_IDENTIFIER,
        (uint8_t)((did >> 8U) & 0xFFU),
        (uint8_t)(did & 0xFFU),
    };
    return run_uds_query(ecu, req, sizeof(req), now_us, max_steps);
}

bh_status_t bh_ev_diag_ecu_query_dtcs(bh_ev_diag_ecu_t *ecu,
                                      uint8_t status_mask,
                                      uint64_t now_us,
                                      uint32_t max_steps) {
    uint8_t req[3] = {
        BH_UDS_SID_READ_DTC_INFORMATION,
        0x02U, /* reportDTCByStatusMask */
        status_mask,
    };
    return run_uds_query(ecu, req, sizeof(req), now_us, max_steps);
}
