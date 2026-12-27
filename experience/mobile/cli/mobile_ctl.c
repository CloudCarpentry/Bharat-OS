/*
 * Minimal native Bharat-OS mobile CLI client (Task E).
 * Demonstrates capability-mediated IPC against mobile.telephony (simulated).
 * Does not modify the compositor or desktop shell.
 */

#include <stdio.h>
#include <string.h>
#include "sim_cellular_service.h"

static uint64_t host_demo_clock_ms(void *ctx) {
    (void)ctx;
    return 1000ULL;
}

static void init_hdr(bh_tel_msg_header_t *hdr, uint32_t opcode, uint32_t payload_bytes, uint32_t seq) {
    memset(hdr, 0, sizeof(*hdr));
    hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
    hdr->opcode = opcode;
    hdr->payload_bytes = payload_bytes;
    hdr->seq_id = seq;
}

int main(void) {
    bh_sim_cellular_service_t svc;
    if (bh_sim_cell_init(&svc, host_demo_clock_ms, NULL) != BH_TEL_OK) {
        printf("MOBILE_CTL: init failed\n");
        return 1;
    }
    bh_sim_cell_set_sim(&svc, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&svc, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "BharatSimNet");
    bh_sim_cell_set_signal(&svc, -75, -95, 18, 4U);
    (void)bh_sim_cell_inject_incoming_sms(&svc, "+911234567890", "Welcome to Bharat-OS Mobile [SIMULATED]");

    const uint32_t full_caps = BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL |
                               BH_TEL_CAP_SMS_READ | BH_TEL_CAP_SMS_SEND |
                               BH_TEL_CAP_DATA_CONTROL | BH_TEL_CAP_RADIO_POWER;

    bh_tel_msg_header_t req, resp;
    uint8_t buf[256];
    uint32_t rlen = 0U;

    /* 1. Query SIM state */
    init_hdr(&req, BH_TEL_OP_GET_SIM_STATUS, 0U, 1U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK) {
        const bh_sim_status_t *sim = (const bh_sim_status_t *)buf;
        printf("[SIMULATED] SIM state=%u simulated=%u retries=%u\n",
               sim->state, sim->is_simulated, sim->pin_retries_left);
    }

    /* 2. Query network registration */
    init_hdr(&req, BH_TEL_OP_GET_REG_STATUS, 0U, 2U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK) {
        const bh_reg_status_t *reg = (const bh_reg_status_t *)buf;
        printf("[SIMULATED] Network reg=%u rat=%u op=%s mcc=%u mnc=%u\n",
               reg->state, reg->rat, reg->operator_name, reg->mcc, reg->mnc);
    }

    /* 3. Initiate a simulated call */
    const char *dial_num = "+919876543210";
    init_hdr(&req, BH_TEL_OP_DIAL_CALL, (uint32_t)strlen(dial_num), 3U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, dial_num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_OK) {
        const bh_call_info_t *call = (const bh_call_info_t *)buf;
        printf("[SIMULATED] Call id=%u state=%u peer=%s\n", call->call_id, call->state, call->peer_number);
    }
    init_hdr(&req, BH_TEL_OP_HANGUP_CALL, 0U, 4U);
    (void)bh_tel_ipc_dispatch(&svc, full_caps, &req, NULL, 0U, &resp, buf, &rlen);

    /* 4. Receive a simulated SMS */
    init_hdr(&req, BH_TEL_OP_RECV_SMS, 0U, 5U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK) {
        const bh_sms_message_t *sms = (const bh_sms_message_t *)buf;
        printf("[SIMULATED] SMS id=%u from=%s text=\"%s\"\n", sms->msg_id, sms->peer_number, sms->text);
    }

    /* 5. Connect and disconnect simulated mobile data */
    const char *apn = "bharat.sim.apn";
    init_hdr(&req, BH_TEL_OP_CONNECT_DATA, (uint32_t)strlen(apn), 6U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, apn, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_OK) {
        const bh_data_session_t *ds = (const bh_data_session_t *)buf;
        printf("[SIMULATED] Data connected id=%u apn=%s ip=0x%08x\n", ds->session_id, ds->apn, ds->ipv4_addr);
    }
    init_hdr(&req, BH_TEL_OP_DISCONNECT_DATA, 0U, 7U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK) {
        const bh_data_session_t *ds = (const bh_data_session_t *)buf;
        printf("[SIMULATED] Data disconnected state=%u\n", ds->state);
    }

    /* 6. Toggle simulated airplane mode */
    uint8_t ap_on = 1U;
    init_hdr(&req, BH_TEL_OP_SET_AIRPLANE_MODE, sizeof(ap_on), 8U);
    if (bh_tel_ipc_dispatch(&svc, full_caps, &req, &ap_on, sizeof(ap_on), &resp, buf, &rlen) == BH_TEL_OK) {
        printf("[SIMULATED] Airplane mode enabled\n");
    }

    return 0;
}
