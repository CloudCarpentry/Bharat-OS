/*
 * mobile_telephony — Native Userspace Telephony Service (BH-MOB-029 / WP-003R)
 *
 * Deny-by-default authorization: unknown callers receive 0 capabilities.
 * Only trusted system authorities (init / process_manager, PID <= 4 or
 * kernel-delivered BH_IPC_AUTHORITY_TYPE_PROCESS) may grant or revoke
 * client capabilities via BH_TEL_OP_GRANT_CLIENT / BH_TEL_OP_REVOKE_CLIENT.
 */

#include "telephony_service_ipc.h"

#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <ipc_user.h>
#include <string.h>

#define TELEPHONY_EVENT_LOOP_TICKS 20U
#define TELEPHONY_TRUSTED_AUTHORITY_MAX_PID 8ULL

static uint64_t native_clock_ms(void *ctx) {
    (void)ctx;
    uint64_t now_ns = 0ULL;
    if (bharat_runtime_now_ns(&now_ns) == 0) {
        return now_ns / 1000000ULL;
    }
    /* Never fabricate elapsed time when the monotonic clock fails */
    return 0ULL;
}

static uint8_t is_trusted_authority(const bh_ipc_receive_envelope_v1_t *env) {
    if (!env || (env->valid_fields & BH_IPC_ENVELOPE_F_SENDER_PID) == 0ULL) {
        return 0U;
    }
    if (env->sender_pid >= 1ULL && env->sender_pid <= TELEPHONY_TRUSTED_AUTHORITY_MAX_PID) {
        return 1U;
    }
    if ((env->valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) != 0ULL &&
        env->authority_cap != 0U &&
        env->authority_object_type == BH_IPC_AUTHORITY_TYPE_PROCESS) {
        return 1U;
    }
    return 0U;
}

static void service_loop(bharat_ipc_endpoint_t endpoint, bh_tel_server_t *srv) {
    static uint8_t req_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];
    static uint8_t resp_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];
    bharat_ipc_answer_t answer = {0};

    for (;;) {
        bharat_ipc_msg_header_t header = {0};
        bh_ipc_receive_envelope_v1_t envelope = {0};
        memset(req_buf, 0, sizeof(req_buf));

        const int32_t status = bharat_ipc_answer_and_recv(
            &answer, endpoint, &header, req_buf, sizeof(req_buf),
            TELEPHONY_EVENT_LOOP_TICKS, &envelope);
        answer = (bharat_ipc_answer_t){0};

        if (status != BHARAT_IPC_STATUS_OK) {
            bharat_sched_yield();
            continue;
        }

        const uint8_t trusted = is_trusted_authority(&envelope);
        if (envelope.authority_cap != 0U) {
            (void)bharat_ipc_endpoint_close(envelope.authority_cap);
        }
        if (envelope.reply_send_cap == 0U) {
            continue;
        }

        if (header.header_version != BHARAT_IPC_HEADER_VERSION_V1 ||
            header.service_id != BHARAT_SERVICE_TELEPHONY_V1 ||
            header.interface_version != BH_TELEPHONY_ABI_VERSION ||
            header.payload_size > sizeof(req_buf) ||
            (envelope.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PID) == 0ULL ||
            envelope.sender_pid == 0ULL) {
            answer = (bharat_ipc_answer_t){
                .reply_cap = envelope.reply_send_cap,
                .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                           .service_id = BHARAT_SERVICE_TELEPHONY_V1,
                           .interface_version = BH_TELEPHONY_ABI_VERSION,
                           .opcode = header.opcode,
                           .message_id = header.message_id,
                           .status = BH_TEL_ERR_MALFORMED,
                           .payload_size = 0U},
            };
            continue;
        }

        const uint64_t obj = (envelope.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT)
                                 ? envelope.sender_process_object_id
                                 : 0ULL;
        const uint64_t sess = (envelope.valid_fields & BH_IPC_ENVELOPE_F_BOOT_SESSION)
                                  ? envelope.boot_session_id
                                  : 0ULL;

        /* Trusted policy grant / revocation endpoints */
        if (header.opcode == BH_TEL_OP_GRANT_CLIENT || header.opcode == BH_TEL_OP_REVOKE_CLIENT) {
            bh_tel_status_t acl_st = BH_TEL_ERR_UNAUTHORIZED;
            if (trusted) {
                if (header.payload_size != sizeof(bh_tel_acl_grant_req_t)) {
                    acl_st = BH_TEL_ERR_MALFORMED;
                } else {
                    bh_tel_acl_grant_req_t greq;
                    memcpy(&greq, req_buf, sizeof(greq));
                    if (header.opcode == BH_TEL_OP_GRANT_CLIENT) {
                        acl_st = bh_tel_server_grant_client_identity(
                            srv, greq.target_pid, greq.target_process_object_id, sess, greq.granted_caps);
                    } else {
                        bh_tel_server_revoke_client(srv, greq.target_pid);
                        acl_st = BH_TEL_OK;
                    }
                }
            }
            answer = (bharat_ipc_answer_t){
                .reply_cap = envelope.reply_send_cap,
                .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                           .service_id = BHARAT_SERVICE_TELEPHONY_V1,
                           .interface_version = BH_TELEPHONY_ABI_VERSION,
                           .opcode = header.opcode,
                           .message_id = header.message_id,
                           .status = acl_st,
                           .payload_size = 0U},
            };
            continue;
        }

        bh_tel_msg_header_t tel_req = {
            .abi_version = header.interface_version,
            .opcode = header.opcode,
            .payload_bytes = header.payload_size,
            .seq_id = (uint32_t)header.message_id,
            .status = 0,
            .flags = 0U, /* Never trust wire flags */
        };
        bh_tel_msg_header_t tel_resp = {0};
        uint32_t resp_len = 0U;
        memset(resp_buf, 0, sizeof(resp_buf));

        (void)bh_tel_server_handle_request_id(
            srv, envelope.sender_pid, obj, sess,
            &tel_req, req_buf, header.payload_size,
            &tel_resp, resp_buf, sizeof(resp_buf), &resp_len);

        answer = (bharat_ipc_answer_t){
            .reply_cap = envelope.reply_send_cap,
            .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                       .service_id = BHARAT_SERVICE_TELEPHONY_V1,
                       .interface_version = BH_TELEPHONY_ABI_VERSION,
                       .opcode = header.opcode,
                       .message_id = header.message_id,
                       .status = tel_resp.status,
                       .payload_size = resp_len},
            .payload = (resp_len > 0U) ? resp_buf : NULL,
        };
    }
}

int main(void) {
    static bh_tel_server_t srv;
    uint32_t send_cap = 0U;
    uint32_t receive_cap = 0U;

    if (bh_tel_server_init(&srv, native_clock_ms, NULL) != BH_TEL_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_INTERNAL);
        return 1;
    }
    /* Pre-insert simulated SIM & register on simulated network for QEMU mobile demo */
    bh_sim_cell_set_sim(&srv.sim, BH_SIM_STATE_READY, "1234");
    bh_sim_cell_set_network(&srv.sim, BH_REG_STATE_HOME, BH_RAT_LTE, 404U, 45U, "BharatSim");
    bh_sim_cell_set_signal(&srv.sim, -75, -95, 18, 4U);

    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) {
        return 1;
    }
    if (namesvc_register(BH_TELEPHONY_SERVICE_NAME, BHARAT_SERVICE_TELEPHONY_V1,
                         send_cap, BH_TELEPHONY_ABI_VERSION, 0U) != NAMESVC_STATUS_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
        return 1;
    }
    bharat_runtime_log("MOBILE_TELEPHONY: READY\n");
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) {
        return 1;
    }

    service_loop(receive_cap, &srv);
    return 0;
}
