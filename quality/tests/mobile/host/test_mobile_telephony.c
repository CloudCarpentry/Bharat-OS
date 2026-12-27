#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "sim_cellular_service.h"

static uint64_t g_fake_clock_ms = 1000ULL;

static uint64_t test_clock_ms(void *ctx) {
    (void)ctx;
    return g_fake_clock_ms;
}

static void mk_hdr(bh_tel_msg_header_t *hdr, uint32_t op, uint32_t len, uint32_t seq) {
    memset(hdr, 0, sizeof(*hdr));
    hdr->abi_version = BH_TELEPHONY_ABI_VERSION;
    hdr->opcode = op;
    hdr->payload_bytes = len;
    hdr->seq_id = seq;
}

static void test_ipc_validation_and_capabilities(void) {
    bh_sim_cellular_service_t svc;
    assert(bh_sim_cell_init(&svc, test_clock_ms, NULL) == BH_TEL_OK);

    bh_tel_msg_header_t req, resp;
    uint8_t buf[256];
    uint32_t rlen = 0U;

    /* Bad ABI version */
    mk_hdr(&req, BH_TEL_OP_GET_SIM_STATUS, 0U, 1U);
    req.abi_version = 99U;
    assert(bh_tel_ipc_dispatch(&svc, BH_TEL_CAP_READ_STATE, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_ERR_INVALID_ARG);

    /* Payload length mismatch */
    mk_hdr(&req, BH_TEL_OP_GET_SIM_STATUS, 4U, 2U);
    assert(bh_tel_ipc_dispatch(&svc, BH_TEL_CAP_READ_STATE, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_ERR_INVALID_ARG);

    /* Unauthorized dial with only READ_STATE */
    const char *num = "+9111223344";
    mk_hdr(&req, BH_TEL_OP_DIAL_CALL, (uint32_t)strlen(num), 3U);
    assert(bh_tel_ipc_dispatch(&svc, BH_TEL_CAP_READ_STATE, &req, num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_UNAUTHORIZED);
}

static void test_sim_state_and_pin_security(void) {
    bh_sim_cellular_service_t svc;
    assert(bh_sim_cell_init(&svc, test_clock_ms, NULL) == BH_TEL_OK);

    bh_tel_msg_header_t req, resp;
    uint8_t buf[256];
    uint32_t rlen = 0U;
    const uint32_t caps = BH_TEL_CAP_READ_STATE | BH_TEL_CAP_SIM_ADMIN;

    /* Initially ABSENT -> dial fails with NO_SIM */
    const char *num = "100";
    mk_hdr(&req, BH_TEL_OP_DIAL_CALL, (uint32_t)strlen(num), 1U);
    assert(bh_tel_ipc_dispatch(&svc, caps | BH_TEL_CAP_CALL_CONTROL, &req, num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_NO_SIM);

    /* PIN required -> wrong PIN decrements retries, correct PIN unlocks */
    bh_sim_cell_set_sim(&svc, BH_SIM_STATE_PIN_REQUIRED, "4321");
    const char *bad_pin = "0000";
    mk_hdr(&req, BH_TEL_OP_UNLOCK_SIM, (uint32_t)strlen(bad_pin), 2U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, bad_pin, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_UNAUTHORIZED);

    mk_hdr(&req, BH_TEL_OP_GET_SIM_STATUS, 0U, 3U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK);
    const bh_sim_status_t *sim = (const bh_sim_status_t *)buf;
    assert(sim->state == BH_SIM_STATE_PIN_REQUIRED);
    assert(sim->pin_retries_left == 2U);
    assert(sim->is_simulated == 1U);

    const char *good_pin = "4321";
    mk_hdr(&req, BH_TEL_OP_UNLOCK_SIM, (uint32_t)strlen(good_pin), 4U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, good_pin, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_OK);
    assert(svc.sim_state.sim_state == BH_SIM_STATE_READY);

    /* 3 wrong PINs lock to PUK_REQUIRED */
    bh_sim_cell_set_sim(&svc, BH_SIM_STATE_PIN_REQUIRED, "9999");
    svc.sim_state.pin_retries = 1U;
    mk_hdr(&req, BH_TEL_OP_UNLOCK_SIM, (uint32_t)strlen(bad_pin), 5U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, bad_pin, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_UNAUTHORIZED);
    assert(svc.sim_state.sim_state == BH_SIM_STATE_PUK_REQUIRED);
}

static void test_registration_call_sms_data_and_airplane(void) {
    bh_sim_cellular_service_t svc;
    assert(bh_sim_cell_init(&svc, test_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&svc, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&svc, BH_REG_STATE_HOME, BH_RAT_NR_5G, 404U, 10U, "Bharat5G");
    bh_sim_cell_set_signal(&svc, -70, -90, 20, 4U);

    const uint32_t caps = BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL |
                          BH_TEL_CAP_SMS_SEND | BH_TEL_CAP_SMS_READ |
                          BH_TEL_CAP_DATA_CONTROL | BH_TEL_CAP_RADIO_POWER;
    bh_tel_msg_header_t req, resp;
    uint8_t buf[256];
    uint32_t rlen = 0U;

    /* Outgoing call lifecycle */
    const char *num = "+919988776655";
    mk_hdr(&req, BH_TEL_OP_DIAL_CALL, (uint32_t)strlen(num), 1U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_OK);
    assert(((const bh_call_info_t *)buf)->state == BH_CALL_STATE_DIALING);
    assert(bh_sim_cell_advance_outgoing_call(&svc) == BH_TEL_OK);
    assert(svc.sim_state.call.state == BH_CALL_STATE_ACTIVE);
    /* Busy while active */
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_BUSY);
    mk_hdr(&req, BH_TEL_OP_HANGUP_CALL, 0U, 2U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK);

    /* Incoming call lifecycle */
    assert(bh_sim_cell_inject_incoming_call(&svc, "+9112345") == BH_TEL_OK);
    mk_hdr(&req, BH_TEL_OP_ANSWER_CALL, 0U, 3U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK);
    assert(((const bh_call_info_t *)buf)->state == BH_CALL_STATE_ACTIVE);

    /* SMS send + receive */
    bh_sms_message_t out_sms;
    memset(&out_sms, 0, sizeof(out_sms));
    memcpy(out_sms.peer_number, "+9112345", 9U);
    memcpy(out_sms.text, "Hello", 6U);
    mk_hdr(&req, BH_TEL_OP_SEND_SMS, sizeof(out_sms), 4U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, &out_sms, sizeof(out_sms), &resp, buf, &rlen) == BH_TEL_OK);
    assert(((const bh_sms_message_t *)buf)->state == BH_SMS_STATE_SENT);

    assert(bh_sim_cell_inject_incoming_sms(&svc, "+9112345", "Reply") == BH_TEL_OK);
    mk_hdr(&req, BH_TEL_OP_RECV_SMS, 0U, 5U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK);
    assert(strcmp(((const bh_sms_message_t *)buf)->text, "Reply") == 0);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_ERR_NOT_FOUND);

    /* Data session + airplane mode teardown */
    const char *apn = "net.sim";
    mk_hdr(&req, BH_TEL_OP_CONNECT_DATA, (uint32_t)strlen(apn), 6U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, apn, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_OK);
    assert(((const bh_data_session_t *)buf)->state == BH_DATA_STATE_CONNECTED);

    uint8_t ap = 1U;
    mk_hdr(&req, BH_TEL_OP_SET_AIRPLANE_MODE, 1U, 7U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, &ap, 1U, &resp, buf, &rlen) == BH_TEL_OK);
    assert(svc.sim_state.data.state == BH_DATA_STATE_DISCONNECTED);
    assert(svc.sim_state.call.state == BH_CALL_STATE_IDLE);
    mk_hdr(&req, BH_TEL_OP_CONNECT_DATA, (uint32_t)strlen(apn), 8U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, apn, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_AIRPLANE_MODE);
}

static void test_timeouts_fault_restart_malformed_and_phys_unsupported(void) {
    bh_sim_cellular_service_t svc;
    assert(bh_sim_cell_init(&svc, test_clock_ms, NULL) == BH_TEL_OK);
    bh_sim_cell_set_sim(&svc, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&svc, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "SimNet");

    const uint32_t caps = BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL | BH_TEL_CAP_RADIO_POWER;
    bh_tel_msg_header_t req, resp;
    uint8_t buf[256];
    uint32_t rlen = 0U;

    /* Timeout */
    bh_sim_cell_set_command_delay(&svc, 2000U);
    const char *num = "101";
    mk_hdr(&req, BH_TEL_OP_DIAL_CALL, (uint32_t)strlen(num), 1U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_TIMEOUT);
    bh_sim_cell_set_command_delay(&svc, 0U);

    /* Modem fault + restart cleanup */
    bh_sim_cell_inject_modem_fault(&svc);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, num, req.payload_bytes, &resp, buf, &rlen) == BH_TEL_ERR_MODEM_DOWN);
    mk_hdr(&req, BH_TEL_OP_RESTART_MODEM, 0U, 2U);
    assert(bh_tel_ipc_dispatch(&svc, caps, &req, NULL, 0U, &resp, buf, &rlen) == BH_TEL_OK);
    assert(svc.sim_state.modem_state == BH_MODEM_STATE_READY);
    assert(svc.sim_state.restart_count == 1U);

    /* Malformed modem frames */
    assert(bh_modem_validate_response_frame("OK\r\n", 4U) == BH_TEL_OK);
    assert(bh_modem_validate_response_frame("NO_CRLF", 7U) == BH_TEL_ERR_MALFORMED);
    assert(bh_modem_validate_response_frame("", 0U) == BH_TEL_ERR_MALFORMED);
    assert(bh_modem_validate_response_frame("BAD\x01\r\n", 6U) == BH_TEL_ERR_MALFORMED);

    /* Physical backend fails closed with BH_TEL_ERR_UNSUPPORTED */
    bh_modem_backend_t phys;
    bh_modem_info_t info;
    bh_modem_backend_bind(&phys, bh_modem_phys_backend_ops(), NULL, test_clock_ms, NULL);
    assert(phys.ops->init(&phys) == BH_TEL_ERR_UNSUPPORTED);
    assert(phys.ops->get_info(&phys, &info) == BH_TEL_ERR_UNSUPPORTED);
    assert(info.is_simulated == 0U);
}

int main(void) {
    test_ipc_validation_and_capabilities();
    test_sim_state_and_pin_security();
    test_registration_call_sms_data_and_airplane();
    test_timeouts_fault_restart_malformed_and_phys_unsupported();
    printf("MOBILE_HOST_TESTS: ALL_PASSED\n");
    return 0;
}
