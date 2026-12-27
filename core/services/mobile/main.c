/*
 * mobile_telephony — Native Userspace Telephony Service (BH-MOB-029)
 *
 * Registers "mobile.telephony" with namesvc, receives authenticated kernel IPC
 * envelopes via bharat_ipc_answer_and_recv(), derives client identity and rights
 * from kernel metadata (never client-supplied flags), and replies via the
 * kernel-provided reply capability.
 */

#include "telephony_service_ipc.h"

#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <ipc_user.h>
#include <string.h>

#define TELEPHONY_EVENT_LOOP_TICKS 20U
#define TELEPHONY_DEFAULT_CLIENT_CAPS                                            \
    (BH_TEL_CAP_READ_STATE | BH_TEL_CAP_CALL_CONTROL | BH_TEL_CAP_SMS_READ |   \
     BH_TEL_CAP_SMS_SEND | BH_TEL_CAP_DATA_CONTROL | BH_TEL_CAP_RADIO_POWER)

static uint64_t native_clock_ms(void *ctx) {
    (void)ctx;
    uint64_t now_ns = 0ULL;
    if (bharat_runtime_now_ns(&now_ns) == 0) {
        return now_ns / 1000000ULL;
    }
    static uint64_t fallback_ms = 1000ULL;
    fallback_ms += 10ULL;
    return fallback_ms;
}

static void register_or_verify_client(bh_tel_server_t *srv,
                                      const bh_ipc_receive_envelope_v1_t *env) {
    uint64_t pid = env->sender_pid;
    uint64_t obj = (env->valid_fields & BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT)
                       ? env->sender_process_object_id
                       : 0ULL;
    uint64_t sess = (env->valid_fields & BH_IPC_ENVELOPE_F_BOOT_SESSION)
                        ? env->boot_session_id
                        : 0ULL;

    for (uint32_t i = 0U; i < BH_TEL_MAX_CLIENTS; ++i) {
        if (srv->acl[i].active && srv->acl[i].sender_pid == pid) {
            /* If PID was reused with a new process object or boot session, re-bind policy cleanly */
            if ((obj != 0ULL && srv->acl[i].process_object_id != obj) ||
                (sess != 0ULL && srv->acl[i].boot_session_id != sess)) {
                (void)bh_tel_server_grant_client_identity(
                    srv, pid, obj, sess, TELEPHONY_DEFAULT_CLIENT_CAPS);
            }
            return;
        }
    }
    (void)bh_tel_server_grant_client_identity(
        srv, pid, obj, sess, TELEPHONY_DEFAULT_CLIENT_CAPS);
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

        register_or_verify_client(srv, &envelope);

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

        const uint64_t obj = (envelope.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT)
                                 ? envelope.sender_process_object_id
                                 : 0ULL;
        const uint64_t sess = (envelope.valid_fields & BH_IPC_ENVELOPE_F_BOOT_SESSION)
                                  ? envelope.boot_session_id
                                  : 0ULL;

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
