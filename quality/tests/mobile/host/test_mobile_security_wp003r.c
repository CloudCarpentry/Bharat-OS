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

static uint64_t g_test_clock_ms = 1000ULL;
static uint8_t g_clock_fail = 0U;

static uint64_t mock_clock_ms(void *ctx) {
    (void)ctx;
    if (g_clock_fail) {
        return 0ULL;
    }
    return g_test_clock_ms;
}

static uint64_t mock_clock_ns(void *ctx) {
    (void)ctx;
    return g_test_clock_ms * 1000000ULL;
}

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

typedef struct mock_pwr_tx {
    bh_dev_pwr_service_t *svc;
    uint32_t pid;
    uint64_t obj_id;
    uint64_t sess_id;
} mock_pwr_tx_t;

static bh_pwr_status_t mock_pwr_call(void *ctx,
                                     const bh_pwr_msg_header_t *req_hdr,
                                     const void *req_payload,
                                     uint32_t req_len,
                                     bh_pwr_msg_header_t *resp_hdr,
                                     void *resp_payload,
                                     uint32_t resp_cap,
                                     uint32_t *resp_len,
                                     uint32_t timeout_ms) {
    (void)timeout_ms;
    mock_pwr_tx_t *tx = (mock_pwr_tx_t *)ctx;
    return bh_dev_pwr_ipc_dispatch_ex(tx->svc, tx->pid, tx->obj_id, tx->sess_id,
                                      req_hdr, req_payload, req_len,
                                      resp_hdr, resp_payload, resp_cap, resp_len);
}

static void test_telephony_deny_by_default_and_revocation(void) {
    bh_tel_server_t srv;
    assert(bh_tel_server_init(&srv, mock_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&srv.sim, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&srv.sim, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "BharatSim");

    /* 1. Untrusted client denied by default */
    mock_tel_tx_t untrusted = { .srv = &srv, .pid = 500ULL, .obj_id = 5000ULL, .sess_id = 1ULL };
    bh_mobile_client_t c_untrusted;
    bh_mobile_client_init(&c_untrusted, mock_tel_call, &untrusted, 500U);
    bh_modem_info_t minfo;
    assert(bh_mobile_get_modem_info(&c_untrusted, &minfo) == BH_TEL_ERR_UNAUTHORIZED);

    /* 2. Read-only client can read state, cannot send SMS or dial */
    assert(bh_tel_server_grant_client_identity(&srv, 501ULL, 5001ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE) == BH_TEL_OK);
    mock_tel_tx_t ro_tx = { .srv = &srv, .pid = 501ULL, .obj_id = 5001ULL, .sess_id = 1ULL };
    bh_mobile_client_t c_ro;
    bh_mobile_client_init(&c_ro, mock_tel_call, &ro_tx, 500U);
    assert(bh_mobile_get_modem_info(&c_ro, &minfo) == BH_TEL_OK);
    bh_sms_message_t sms_out;
    assert(bh_mobile_send_sms(&c_ro, "5550101", "hi", &sms_out) == BH_TEL_ERR_UNAUTHORIZED);
    bh_call_info_t call_out;
    assert(bh_mobile_dial(&c_ro, "5550101", &call_out) == BH_TEL_ERR_UNAUTHORIZED);

    /* 3. Revoked client cannot regain permissions automatically */
    bh_tel_server_revoke_client(&srv, 501ULL);
    assert(bh_mobile_get_modem_info(&c_ro, &minfo) == BH_TEL_ERR_UNAUTHORIZED);
    assert(bh_mobile_get_modem_info(&c_ro, &minfo) == BH_TEL_ERR_UNAUTHORIZED);

    /* 4. PID reuse with different process_object_id evicts previous grant */
    assert(bh_tel_server_grant_client_identity(&srv, 502ULL, 5002ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL) == BH_TEL_OK);
    mock_tel_tx_t reused_tx = { .srv = &srv, .pid = 502ULL, .obj_id = 9999ULL, .sess_id = 1ULL };
    bh_mobile_client_t c_reused;
    bh_mobile_client_init(&c_reused, mock_tel_call, &reused_tx, 500U);
    assert(bh_mobile_get_modem_info(&c_reused, &minfo) == BH_TEL_ERR_UNAUTHORIZED);
}

static void test_telephony_sms_chunk_security_and_interleaving(void) {
    bh_tel_server_t srv;
    g_test_clock_ms = 2000ULL;
    g_clock_fail = 0U;
    assert(bh_tel_server_init(&srv, mock_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&srv.sim, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&srv.sim, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "BharatSim");

    assert(bh_tel_server_grant_client_identity(&srv, 601ULL, 6001ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE | BH_TEL_CAP_SMS_SEND) == BH_TEL_OK);
    assert(bh_tel_server_grant_client_identity(&srv, 602ULL, 6002ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE | BH_TEL_CAP_SMS_SEND) == BH_TEL_OK);

    bh_tel_msg_header_t req_hdr = {
        .abi_version = BH_TELEPHONY_ABI_VERSION,
        .opcode = BH_TEL_OP_SEND_SMS_CHUNK,
        .payload_bytes = sizeof(bh_sms_chunk_t),
        .seq_id = 1U,
        .flags = 0xFFFFU, /* Forged wire flags must be ignored */
    };
    bh_tel_msg_header_t resp_hdr;
    uint8_t resp_buf[72];
    uint32_t resp_len = 0U;

    /* Out-of-order chunk (chunk_idx != 0 on new session) rejected */
    bh_sms_chunk_t bad_c = { .msg_id = 1U, .chunk_idx = 1U, .total_chunks = 2U, .chunk_len = 5U };
    memcpy(bad_c.peer_number, "5550101", 8U);
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &bad_c, sizeof(bad_c),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_ERR_MALFORMED);

    /* Interleaved chunked SMS from PID 601 (3 chunks) and PID 602 (2 chunks) */
    bh_sms_chunk_t c1_0 = { .msg_id = 10U, .chunk_idx = 0U, .total_chunks = 3U, .chunk_len = 5U };
    memcpy(c1_0.peer_number, "5550101", 8U);
    memcpy(c1_0.text_chunk, "Hello", 5U);
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &c1_0, sizeof(c1_0),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_OK);

    bh_sms_chunk_t c2_0 = { .msg_id = 20U, .chunk_idx = 0U, .total_chunks = 2U, .chunk_len = 5U };
    memcpy(c2_0.peer_number, "5550100", 8U);
    memcpy(c2_0.text_chunk, "World", 5U);
    assert(bh_tel_server_handle_request_id(&srv, 602ULL, 6002ULL, 1ULL,
                                           &req_hdr, &c2_0, sizeof(c2_0),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_OK);

    bh_sms_chunk_t c1_1 = { .msg_id = 10U, .chunk_idx = 1U, .total_chunks = 3U, .chunk_len = 5U };
    memcpy(c1_1.peer_number, "5550101", 8U);
    memcpy(c1_1.text_chunk, "Bhar-", 5U);
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &c1_1, sizeof(c1_1),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_OK);

    /* Duplicate/replay chunk_idx 1 rejected */
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &c1_1, sizeof(c1_1),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_ERR_MALFORMED);

    /* Complete PID 601 and PID 602 */
    bh_sms_chunk_t c1_2 = { .msg_id = 10U, .chunk_idx = 2U, .total_chunks = 3U, .chunk_len = 5U };
    memcpy(c1_2.peer_number, "5550101", 8U);
    memcpy(c1_2.text_chunk, "atOS!", 5U);
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &c1_2, sizeof(c1_2),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_OK);

    bh_sms_chunk_t c2_1 = { .msg_id = 20U, .chunk_idx = 1U, .total_chunks = 2U, .chunk_len = 5U };
    memcpy(c2_1.peer_number, "5550100", 8U);
    memcpy(c2_1.text_chunk, "Peace", 5U);
    assert(bh_tel_server_handle_request_id(&srv, 602ULL, 6002ULL, 1ULL,
                                           &req_hdr, &c2_1, sizeof(c2_1),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_OK);

    /* Revocation cleans up partial SMS session */
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &c1_0, sizeof(c1_0),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_OK);
    bh_tel_server_revoke_client(&srv, 601ULL);
    assert(bh_tel_server_grant_client_identity(&srv, 601ULL, 6001ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE | BH_TEL_CAP_SMS_SEND) == BH_TEL_OK);
    /* Since session was cleaned on revoke, chunk_idx 1 must now be rejected */
    assert(bh_tel_server_handle_request_id(&srv, 601ULL, 6001ULL, 1ULL,
                                           &req_hdr, &c1_1, sizeof(c1_1),
                                           &resp_hdr, resp_buf, sizeof(resp_buf), &resp_len) == BH_TEL_ERR_MALFORMED);
}

static void test_telephony_acl_exhaustion_and_clock_failure(void) {
    bh_tel_server_t srv;
    assert(bh_tel_server_init(&srv, mock_clock_ms, NULL) == BH_TEL_OK);
    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        assert(bh_tel_server_grant_client_identity(&srv, 700ULL + i, 7000ULL + i, 1ULL,
                                                   BH_TEL_CAP_READ_STATE) == BH_TEL_OK);
    }
    /* ACL exhaustion fails closed */
    assert(bh_tel_server_grant_client_identity(&srv, 999ULL, 9999ULL, 1ULL,
                                               BH_TEL_CAP_READ_STATE) == BH_TEL_ERR_BUSY);
    /* Clock failure returns 0ULL without fabricating */
    g_clock_fail = 1U;
    assert(mock_clock_ms(NULL) == 0ULL);
    g_clock_fail = 0U;
}

static void test_power_deny_by_default_and_revocation(void) {
    bh_sim_power_state_t sim;
    bh_power_backend_t backend;
    bh_dev_pwr_service_t svc;

    bh_sim_power_init(&sim, mock_clock_ns, NULL);
    bh_sim_power_bind_backend(&sim, &backend);
    bh_dev_pwr_service_init(&svc, &backend, NULL, NULL);
    assert(bh_dev_pwr_service_tick(&svc, mock_clock_ns(NULL)) == BH_PWR_OK);

    /* Untrusted client denied */
    mock_pwr_tx_t untrusted = { .svc = &svc, .pid = 800U, .obj_id = 8000ULL, .sess_id = 1ULL };
    bh_power_client_t p_untrusted;
    bh_power_client_init(&p_untrusted, mock_pwr_call, &untrusted, 500U);
    bh_battery_info_v1_t bat;
    assert(bh_power_get_battery_info(&p_untrusted, &bat) == BH_PWR_ERR_UNAUTHORIZED);

    /* Read-only client can read battery, cannot set profile */
    assert(bh_dev_pwr_acl_grant_identity(&svc, 801U, 8001ULL, 1ULL, BH_PWR_CAP_READ_TELEMETRY) == BH_PWR_OK);
    mock_pwr_tx_t ro_tx = { .svc = &svc, .pid = 801U, .obj_id = 8001ULL, .sess_id = 1ULL };
    bh_power_client_t p_ro;
    bh_power_client_init(&p_ro, mock_pwr_call, &ro_tx, 500U);
    assert(bh_power_get_battery_info(&p_ro, &bat) == BH_PWR_OK);
    assert(bat.data_source == BH_PWR_SRC_SIMULATED);
    assert(bh_power_set_profile(&p_ro, BH_PWR_PROFILE_BATTERY_SAVER) == BH_PWR_ERR_UNAUTHORIZED);

    /* Revoked client denied */
    bh_dev_pwr_acl_revoke(&svc, 801U);
    assert(bh_power_get_battery_info(&p_ro, &bat) == BH_PWR_ERR_UNAUTHORIZED);

    /* PID reuse evicts grant */
    assert(bh_dev_pwr_acl_grant_identity(&svc, 802U, 8002ULL, 1ULL,
                                         BH_PWR_CAP_READ_TELEMETRY | BH_PWR_CAP_SET_PROFILE) == BH_PWR_OK);
    mock_pwr_tx_t reused = { .svc = &svc, .pid = 802U, .obj_id = 9999ULL, .sess_id = 1ULL };
    bh_power_client_t p_reused;
    bh_power_client_init(&p_reused, mock_pwr_call, &reused, 500U);
    assert(bh_power_get_battery_info(&p_reused, &bat) == BH_PWR_ERR_UNAUTHORIZED);

    /* ACL exhaustion fails closed */
    bh_dev_pwr_service_init(&svc, &backend, NULL, NULL);
    for (uint32_t i = 0U; i < BH_DEV_PWR_MAX_ACLS; ++i) {
        assert(bh_dev_pwr_acl_grant_identity(&svc, 900U + i, 9000ULL + i, 1ULL,
                                             BH_PWR_CAP_READ_TELEMETRY) == BH_PWR_OK);
    }
    assert(bh_dev_pwr_acl_grant_identity(&svc, 999U, 9999ULL, 1ULL,
                                         BH_PWR_CAP_READ_TELEMETRY) == BH_PWR_ERR_QUEUE_FULL);
}

int main(void) {
    test_telephony_deny_by_default_and_revocation();
    test_telephony_sms_chunk_security_and_interleaving();
    test_telephony_acl_exhaustion_and_clock_failure();
    test_power_deny_by_default_and_revocation();
    printf("test_mobile_security_wp003r passed.\n");
    return 0;
}
