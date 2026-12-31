#include "bharat/can_client/can_client.h"

#include <stddef.h>

/*
 * Native Bharat-OS IPC adapter for libcan_client.
 *
 * When running on a target without a bound native CAN service endpoint
 * capability or on constrained RTOS profiles where inline IPC payload cannot
 * carry full CAN RPC requests without an approved shared-buffer transport,
 * fail closed with BH_ERR_NOT_SUPPORTED rather than silently truncating.
 */
static bh_status_t native_ipc_call(void *ctx,
                                   const bh_can_rpc_req_t *req,
                                   bh_can_rpc_resp_t *resp,
                                   uint32_t timeout_ms) {
    (void)ctx;
    (void)req;
    (void)resp;
    (void)timeout_ms;
    return BH_ERR_NOT_SUPPORTED;
}

static const bh_can_transport_ops_t g_native_ipc_transport = {
    .call = native_ipc_call,
};

const bh_can_transport_ops_t *bh_can_native_ipc_transport(void) {
    return &g_native_ipc_transport;
}

bh_status_t bh_can_native_ipc_init(void *ipc_ctx, uint32_t service_endpoint_cap) {
    (void)ipc_ctx;
    if (service_endpoint_cap == 0U) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    return BH_ERR_NOT_SUPPORTED;
}
