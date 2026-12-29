#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <ipc_user.h>
#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/service/service_runtime.h>
#include <bharat/syscalls.h>
#include <bharat/uapi/devmgr/contract.h>
#include <bharat/uapi/init/bootstrap.h>
#include "devmgr_core.h"

bharat_status_t bh_service_handle_msg(bh_service_ctx_t *ctx, const bh_msg_t *msg) {
    return devmgr_handle_message(ctx, msg);
}

static void devmgr_service_loop(bharat_ipc_endpoint_t receive_ep) {
    while (true) {
        bharat_status_t st = devmgr_poll_once(receive_ep);
        if (st != BHARAT_IPC_STATUS_OK && st != BHARAT_IPC_STATUS_NOTIFIED) {
            bharat_sched_yield();
        }
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    devmgr_registry_init();

    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    uint32_t send_cap = 0U;
    uint32_t receive_cap = 0U;

    if (startup && startup->bootstrap.service_receive_endpoint != 0U) {
        receive_cap = (uint32_t)startup->bootstrap.service_receive_endpoint;
    } else if (ipc_endpoint_create(&send_cap, &receive_cap) != 0 || receive_cap == 0U) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }

    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) {
        return 1;
    }

    if (send_cap != 0U) {
        if (namesvc_register(DEVMGR_SERVICE_NAME, BHARAT_SERVICE_DEVMGR, send_cap,
                             DEVMGR_INTERFACE_VERSION_V1, 0) != NAMESVC_STATUS_OK) {
            (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
            return 1;
        }
    }

    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) {
        return 1;
    }

    devmgr_service_loop((bharat_ipc_endpoint_t)receive_cap);
    return 0;
}