#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "bharat_telephony_v1.h"
#include "telephony_service_ipc.h"
#include "bharat_mobile_sdk.h"
#include "bharat_battery_v1.h"
#include "bharat_power_sdk.h"
#include "power_framework.h"
#include "simulation/sim_power_backend.h"
#include "power_backend_adapter.h"

typedef struct mock_tel_tx {
    bh_tel_server_t *srv;
    uint64_t pid;
    uint64_t obj_id;
    uint64_t sess_id;
} mock_tel_tx_t;

static bh_tel_status_t mock_tel_call(void *ctx,
                                     const bh_tel_msg_header_t *req_hdr,
                                     const void *req_payload,
                                     uint32_t req_len,
                                     bh_tel_msg_header_t *resp_hdr,
                                     void *resp_payload,
                                     uint32_t resp_cap,
                                     uint32_t *resp_len,
                                     uint32_t timeout_ms) {
    (void)timeout_ms;
    mock_tel_tx_t *tx = (mock_tel_tx_t *)ctx;
    return bh_tel_server_handle_request_id(tx->srv, tx->pid, tx->obj_id, tx->sess_id,
                                           req_hdr, req_payload, req_len,
                                           resp_hdr, resp_payload, resp_cap, resp_len);
}

static uint64_t mock_clock_ms(void *ctx) {
    (void)ctx;
    return 1000ULL;
}

static void test_pid_reuse_and_cross_process_telephony(void) {
    bh_tel_server_t srv;
    assert(bh_tel_server_init(&srv, mock_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&srv.sim, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&srv.sim, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "BharatSim");
    bh_sim_cell_set_signal(&srv.sim, -75, -95, 18, 4U);

    /* Grant PID 101 with obj=1001, sess=1 */
    assert(bh_tel_server_grant_client_identity(&srv, 101ULL, 1001ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL |
                                               BH_TEL_CAP_SMS_SEND | BH_TEL_CAP_SMS_READ |
                                               BH_TEL_CAP_RADIO_POWER) == BH_TEL_OK);
    /* Second independent client PID 102 */
    assert(bh_tel_server_grant_client_identity(&srv, 102ULL, 1002ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE) == BH_TEL_OK);

    mock_tel_tx_t tx1 = { .srv = &srv, .pid = 101ULL, .obj_id = 1001ULL, .sess_id = 1ULL };
    mock_tel_tx_t tx2 = { .srv = &srv, .pid = 102ULL, .obj_id = 1002ULL, .sess_id = 1ULL };
    mock_tel_tx_t tx_reused = { .srv = &srv, .pid = 101ULL, .obj_id = 9999ULL, .sess_id = 1ULL };

    bh_mobile_client_t c1, c2, c_reused;
    bh_mobile_client_init(&c1, mock_tel_call, &tx1, 500U);
    bh_mobile_client_init(&c2, mock_tel_call, &tx2, 500U);
    bh_mobile_client_init(&c_reused, mock_tel_call, &tx_reused, 500U);

    /* Client 1 dials a call; Client 2 observes active call state */
    bh_call_info_t call;
    assert(bh_mobile_dial(&c1, "5550101", &call) == BH_TEL_OK);
    assert(bh_mobile_get_call_state(&c2, &call) == BH_TEL_OK);
    assert(call.state == BH_CALL_STATE_DIALING);
    assert(strcmp(call.peer_number, "5550101") == 0);

    /* Client 2 (read-only) is rejected for dial/airplane */
    assert(bh_mobile_dial(&c2, "999", &call) == BH_TEL_ERR_UNAUTHORIZED);
    assert(bh_mobile_set_airplane_mode(&c2, 1U) == BH_TEL_ERR_UNAUTHORIZED);

    /* Clean up call before PID 101 reuse evicts the old grant */
    assert(bh_mobile_hangup(&c1, &call) == BH_TEL_OK);

    /* Reused PID 101 with different process_object_id is rejected and evicts old grant */
    assert(bh_mobile_get_call_state(&c_reused, &call) == BH_TEL_ERR_UNAUTHORIZED);
    assert(bh_mobile_get_call_state(&c1, &call) == BH_TEL_ERR_UNAUTHORIZED);

    /* Re-grant PID 101 for bounded chunked SMS transfer test */
    assert(bh_tel_server_grant_client_identity(&srv, 101ULL, 1001ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE | BH_TEL_CAP_SMS_SEND) == BH_TEL_OK);

    /* Bounded chunked SMS transfer (64B wire struct <= 72B IPC limit) */
    assert(sizeof(bh_sms_chunk_t) == 64U);
    bh_sms_chunk_t c0 = { .chunk_idx = 0U, .total_chunks = 2U, .chunk_len = 5U };
    memcpy(c0.peer_number, "5550101", 8U);
    memcpy(c0.text_chunk, "Hello", 5U);
    bh_sms_chunk_t c1_chunk = { .chunk_idx = 1U, .total_chunks = 2U, .chunk_len = 6U };
    memcpy(c1_chunk.peer_number, "5550101", 8U);
    memcpy(c1_chunk.text_chunk, " World", 6U);

    bh_tel_msg_header_t req = { .abi_version = BH_TELEPHONY_ABI_VERSION, .opcode = BH_TEL_OP_SEND_SMS_CHUNK, .seq_id = 1U };
    bh_tel_msg_header_t rep;
    bh_sms_chunk_t out_c;
    uint32_t out_len = 0U;
    assert(bh_tel_server_handle_request_id(&srv, 101ULL, 1001ULL, 1ULL, &req, &c0, sizeof(c0), &rep, &out_c, sizeof(out_c), &out_len) == BH_TEL_OK);
    assert(out_c.state == BH_SMS_STATE_QUEUED);
    req.seq_id = 2U;
    assert(bh_tel_server_handle_request_id(&srv, 101ULL, 1001ULL, 1ULL, &req, &c1_chunk, sizeof(c1_chunk), &rep, &out_c, sizeof(out_c), &out_len) == BH_TEL_OK);
    assert(out_c.state == BH_SMS_STATE_SENT);

    printf("WP003_TELEPHONY_IPC_RUNTIME_PASS\n");
}

static void test_bounded_power_thermal_ipc(void) {
    assert(sizeof(bh_thermal_summary_v1_t) == 24U);
    assert(sizeof(bh_thermal_zone_req_v1_t) == 4U);

    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_power_framework_t fw;
    bh_dev_pwr_service_t svc;

    bh_sim_power_init(&sim, NULL, NULL);
    bh_sim_power_bind_backend(&sim, &backend);
    bh_pwr_fw_init(&fw);
    assert(bh_pwr_fw_register(&fw, &backend) == BH_PWR_OK);
    assert(bh_pwr_fw_select(&fw, "simulated-power") == BH_PWR_OK);
    assert(bh_pwr_fw_probe(&fw) == BH_PWR_OK);
    bh_dev_pwr_service_init(&svc, fw.active, NULL, NULL);
    assert(bh_dev_pwr_acl_grant(&svc, 101U, BH_PWR_CAP_READ_TELEMETRY | BH_PWR_CAP_SET_PROFILE) == BH_PWR_OK);
    assert(bh_dev_pwr_service_tick(&svc, 1000000000ULL) == BH_PWR_OK);

    bh_pwr_msg_header_t req = { .abi_version = BH_POWER_ABI_VERSION, .opcode = BH_PWR_OP_GET_THERMAL_SUMMARY, .seq = 1U };
    bh_pwr_msg_header_t rep;
    bh_thermal_summary_v1_t sum;
    uint32_t out_len = 0U;
    assert(bh_dev_pwr_ipc_dispatch(&svc, 101U, &req, NULL, 0U, &rep, &sum, sizeof(sum), &out_len) == BH_PWR_OK);
    assert(sum.zone_count == BH_THERMAL_MAX_ZONES);
    assert(sum.data_source == BH_PWR_SRC_SIMULATED);

    bh_thermal_zone_req_v1_t zreq = { .zone_id = BH_THERMAL_ZONE_CPU };
    bh_thermal_zone_reading_v1_t zread;
    req.opcode = BH_PWR_OP_GET_THERMAL_ZONE;
    req.payload_len = sizeof(zreq);
    assert(bh_dev_pwr_ipc_dispatch(&svc, 101U, &req, &zreq, sizeof(zreq), &rep, &zread, sizeof(zread), &out_len) == BH_PWR_OK);
    assert(zread.validity == BH_PWR_VAL_AVAILABLE);

    printf("WP003_POWER_IPC_RUNTIME_PASS\n");
}

int main(void) {
    test_pid_reuse_and_cross_process_telephony();
    test_bounded_power_thermal_ipc();
    printf("WP003_RUNTIME_TESTS: ALL_PASSED\n");
    return 0;
}
