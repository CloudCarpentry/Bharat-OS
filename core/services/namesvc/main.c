#include <bharat/uapi/service_status.h>
#include <bharat/uapi/services/service_ids.h>
#include <bharat/runtime/runtime.h>
#include <bharat/syscalls.h>
#include <bharat/runtime/freestanding_string.h>
#include <bharat/ipc/ipc.h>
#include <bharat/uapi/services/bootstrap.h>
#include <bharat/uapi/capability/rights.h>
#include "src/registry.h"
#include <bharat/uapi/init/bootstrap.h>
#include "include/ipc_dispatch.h"
#include "bharat/component_version.h"
#include "bharat/buildinfo.h"

extern const bharat_user_startup_t *bharat_runtime_get_startup(void);

BHARAT_REGISTER_COMPONENT(
    BHARAT_COMPONENT_NAME,
    BHARAT_COMPONENT_KIND,
    BHARAT_COMPONENT_VERSION,
    BHARAT_COMPONENT_IFACE,
    0, /* abi version */
    BHARAT_COMPONENT_CHANNEL,
    BHARAT_GIT_SHA,
    BHARAT_GIT_DIRTY,
    BHARAT_BUILD_EPOCH,
    BHARAT_BUILD_TIME_UTC
);

static bharat_status_t namesvc_run(void) {
    // namesvc uses a minimal bootstrap instead of full bharat_runtime_init()
    // to avoid circular dependencies with services it provides.

    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    bharat_ipc_endpoint_t my_endpoint = BHARAT_CAP_INVALID_HANDLE;
    if (startup && startup->bootstrap.service_receive_endpoint) {
        my_endpoint = startup->bootstrap.service_receive_endpoint;
    }
    if (!bharat_cap_is_valid(my_endpoint)) {
        return BHARAT_STATUS_ERR_NOT_FOUND;
    }

    /* The launcher supplies a child-local receive capability for this server.
     * Never manufacture a well-known integer handle or alias a parent CSpace. */
    bharat_runtime_log("BOOTAUTH:NAMESVC_BINDING_OK\n");

    namesvc_registry_init();
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0 ||
        bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return BHARAT_STATUS_ERR_NOT_FOUND;
    bharat_runtime_log("NAMESVC_READY\n");

    bharat_ipc_msg_header_t hdr;
    namesvc_ipc_req_t req;
    namesvc_ipc_res_t res;
    bharat_ipc_answer_t answer = {0};
    bh_ipc_receive_envelope_v1_t env;

    while (1) {
        memset(&hdr, 0, sizeof(hdr));
        memset(&req, 0, sizeof(req));
        memset(&env, 0, sizeof(env));

        int ret = bharat_ipc_answer_and_recv(&answer, my_endpoint, &hdr, &req, sizeof(req),
                                             UINT64_MAX, &env);
        answer = (bharat_ipc_answer_t){0};

        if (ret == BHARAT_IPC_STATUS_OK) {
            memset(&res, 0, sizeof(res));
            /* Only what the kernel says about the sender and its capability counts, and
             * env.reply_send_cap is never authority. */
            hdr.capability_transfer = env.authority_cap;
            namesvc_ipc_handle_request(&hdr, &req, &res, namesvc_registrant(&env));

            /* The registry keeps the capability of a name that it accepted, and no other one */
            if (bharat_cap_is_valid(env.authority_cap) &&
                (hdr.opcode != BHARAT_NAMESVC_OP_REGISTER || res.status != BHARAT_IPC_STATUS_OK)) {
                (void)bharat_ipc_endpoint_close(env.authority_cap);
            }

            /* Sent when this waits for the next request */
            answer.reply_cap = env.reply_send_cap;
            answer.payload = &res;
            answer.header.header_version = BHARAT_IPC_HEADER_VERSION_V1;
            answer.header.message_id = hdr.message_id;
            answer.header.service_id = BHARAT_SERVICE_NAMESVC;
            answer.header.opcode = req.opcode;
            answer.header.payload_size = sizeof(res);
            if (req.opcode == BHARAT_NAMESVC_OP_LOOKUP && res.status == NAMESVC_STATUS_OK &&
                bharat_cap_is_valid(res.u.lookup_res.endpoint)) {
                answer.cap_to_send = res.u.lookup_res.endpoint;
                answer.cap_send_rights = BH_CAP_RIGHT_ENDPOINT_SEND;
            }
        } else {
            bharat_sched_yield();
        }
    }

    return BHARAT_STATUS_OK;
}

int main(int argc, char **argv) {
    bharat_runtime_log("NAMESVC_MAIN_ENTER\n");
    (void)argc;
    (void)argv;

    bharat_status_t run_status = namesvc_run();
    if (run_status != BHARAT_STATUS_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, run_status);
        return 1;
    }

    return 0;
}
