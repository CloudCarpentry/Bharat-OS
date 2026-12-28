/*
 * device_power — Native Userspace Power, Battery & Thermal Service (BH-MOB-029B)
 *
 * Registers "system.device_power" with namesvc, receives authenticated kernel IPC
 * envelopes via bharat_ipc_answer_and_recv(), initializes the deterministic QEMU
 * simulator backend (BH_PWR_SRC_SIMULATED), and enforces capability-protected
 * profile/charging/lifecycle operations.
 */

#include "power_backend_adapter.h"
#include "power_framework.h"
#include "simulation/sim_power_backend.h"

#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <ipc_user.h>
#include <string.h>

#define PWR_EVENT_LOOP_TICKS 20U
#define PWR_TRUSTED_AUTHORITY_MAX_PID 8ULL

static uint64_t native_clock_ns(void *ctx) {
    (void)ctx;
    uint64_t now_ns = 0ULL;
    if (bharat_runtime_now_ns(&now_ns) == 0) {
        return now_ns;
    }
    /* Never fabricate elapsed time when the monotonic clock fails */
    return 0ULL;
}

static uint8_t is_trusted_authority(const bh_ipc_receive_envelope_v1_t *env) {
    if (!env || (env->valid_fields & BH_IPC_ENVELOPE_F_SENDER_PID) == 0ULL) {
        return 0U;
    }
    if (env->sender_pid >= 1ULL && env->sender_pid <= PWR_TRUSTED_AUTHORITY_MAX_PID) {
        return 1U;
    }
    if ((env->valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) != 0ULL &&
        env->authority_cap != 0U &&
        env->authority_object_type == BH_IPC_AUTHORITY_TYPE_PROCESS) {
        return 1U;
    }
    return 0U;
}

static void service_loop(bharat_ipc_endpoint_t endpoint, bh_dev_pwr_service_t *svc) {
    static uint8_t req_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];
    static uint8_t resp_buf[BHARAT_IPC_CONTRACT_PAYLOAD_MAX];
    bharat_ipc_answer_t answer = {0};

    for (;;) {
        bharat_ipc_msg_header_t header = {0};
        bh_ipc_receive_envelope_v1_t envelope = {0};
        memset(req_buf, 0, sizeof(req_buf));

        const int32_t status = bharat_ipc_answer_and_recv(
            &answer, endpoint, &header, req_buf, sizeof(req_buf),
            PWR_EVENT_LOOP_TICKS, &envelope);
        answer = (bharat_ipc_answer_t){0};

        uint64_t now_ns = native_clock_ns(NULL);
        if (now_ns > 0ULL) {
            (void)bh_dev_pwr_service_tick(svc, now_ns);
        }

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
            header.service_id != BHARAT_SERVICE_DEVICE_POWER_V1 ||
            header.interface_version != BH_POWER_ABI_VERSION ||
            header.payload_size > sizeof(req_buf) ||
            (envelope.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PID) == 0ULL ||
            envelope.sender_pid == 0ULL) {
            answer = (bharat_ipc_answer_t){
                .reply_cap = envelope.reply_send_cap,
                .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                           .service_id = BHARAT_SERVICE_DEVICE_POWER_V1,
                           .interface_version = BH_POWER_ABI_VERSION,
                           .opcode = header.opcode,
                           .message_id = header.message_id,
                           .status = BH_PWR_ERR_MALFORMED,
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
        if (header.opcode == BH_PWR_OP_GRANT_CLIENT || header.opcode == BH_PWR_OP_REVOKE_CLIENT) {
            bh_pwr_status_t acl_st = BH_PWR_ERR_UNAUTHORIZED;
            if (trusted) {
                if (header.payload_size != sizeof(bh_pwr_acl_grant_req_v1_t)) {
                    acl_st = BH_PWR_ERR_MALFORMED;
                } else {
                    bh_pwr_acl_grant_req_v1_t greq;
                    memcpy(&greq, req_buf, sizeof(greq));
                    if (header.opcode == BH_PWR_OP_GRANT_CLIENT) {
                        acl_st = bh_dev_pwr_acl_grant_identity(
                            svc, (uint32_t)greq.target_pid, greq.target_process_object_id,
                            sess, greq.granted_caps);
                    } else {
                        bh_dev_pwr_acl_revoke(svc, (uint32_t)greq.target_pid);
                        acl_st = BH_PWR_OK;
                    }
                }
            }
            answer = (bharat_ipc_answer_t){
                .reply_cap = envelope.reply_send_cap,
                .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                           .service_id = BHARAT_SERVICE_DEVICE_POWER_V1,
                           .interface_version = BH_POWER_ABI_VERSION,
                           .opcode = header.opcode,
                           .message_id = header.message_id,
                           .status = acl_st,
                           .payload_size = 0U},
            };
            continue;
        }

        bh_pwr_msg_header_t pwr_req = {
            .abi_version = (uint16_t)header.interface_version,
            .opcode = (uint16_t)header.opcode,
            .seq = (uint32_t)header.message_id,
            .payload_len = header.payload_size,
            .status = 0,
        };
        bh_pwr_msg_header_t pwr_resp = {0};
        uint32_t resp_len = 0U;
        memset(resp_buf, 0, sizeof(resp_buf));

        (void)bh_dev_pwr_ipc_dispatch_ex(
            svc, (uint32_t)envelope.sender_pid, obj, sess,
            &pwr_req, req_buf, header.payload_size,
            &pwr_resp, resp_buf, sizeof(resp_buf), &resp_len);

        answer = (bharat_ipc_answer_t){
            .reply_cap = envelope.reply_send_cap,
            .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                       .service_id = BHARAT_SERVICE_DEVICE_POWER_V1,
                       .interface_version = BH_POWER_ABI_VERSION,
                       .opcode = header.opcode,
                       .message_id = header.message_id,
                       .status = pwr_resp.status,
                       .payload_size = resp_len},
            .payload = (resp_len > 0U) ? resp_buf : NULL,
        };
    }
}

int main(void) {
    static bh_sim_power_state_t sim;
    static bh_power_backend_t sim_backend;
    static bh_power_framework_t fw;
    static bh_dev_pwr_service_t svc;
    uint32_t send_cap = 0U;
    uint32_t receive_cap = 0U;

    bh_sim_power_init(&sim, native_clock_ns, NULL);
    bh_sim_power_bind_backend(&sim, &sim_backend);
    bh_pwr_fw_init(&fw);
    if (bh_pwr_fw_register(&fw, &sim_backend) != BH_PWR_OK ||
        bh_pwr_fw_select(&fw, "simulated-power") != BH_PWR_OK ||
        bh_pwr_fw_probe(&fw) != BH_PWR_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_INTERNAL);
        return 1;
    }

    bh_dev_pwr_service_init(&svc, fw.active, NULL, NULL);
    (void)bh_dev_pwr_service_tick(&svc, native_clock_ns(NULL));

    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) {
        return 1;
    }
    if (namesvc_register(BH_POWER_SERVICE_NAME, BHARAT_SERVICE_DEVICE_POWER_V1,
                         send_cap, BH_POWER_ABI_VERSION, 0U) != NAMESVC_STATUS_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
        return 1;
    }
    bharat_runtime_log("DEVICE_POWER: READY\n");
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) {
        return 1;
    }

    bharat_runtime_log("DEVICE_POWER: LOOP\n");
    service_loop(receive_cap, &svc);
    return 0;
}
