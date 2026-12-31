#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bharat/can_client/can_client.h"
#include "can_service.h"
#include "drivers/can/can_controller.h"
#include <bharat/service/service_runtime.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>

extern int virt_can_register(void);

int32_t bharat_ipc_send_ex(bharat_ipc_endpoint_t ep, const bharat_ipc_msg_header_t *hdr, const void *payload, uint64_t timeout_ticks) {
    (void)ep; (void)hdr; (void)payload; (void)timeout_ticks; return 0;
}
int64_t bharat_syscall(long sysno, long a1, long a2, long a3, long a4, long a5, long a6) {
    (void)sysno; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6; return 0;
}
const bharat_user_startup_t *bharat_runtime_get_startup(void) { return NULL; }
int bharat_bootstrap_report(uint32_t type, int32_t status) {
    (void)type; (void)status; return 0;
}
void bharat_runtime_log(const char *msg) { (void)msg; }

#define CAN_TEST_RIGHT_ALL (CAN_RIGHT_SUBSCRIBE | CAN_RIGHT_TX | CAN_RIGHT_GATEWAY | CAN_RIGHT_LOOPBACK | CAN_RIGHT_DIAG)

typedef struct {
    can_ipc_caller_t caller;
    can_controller_t *ctrl;
    uint32_t service_generation;
    bool inject_timeout;
    bool service_down;
} mock_can_bus_ctx_t;

static can_controller_t *g_tx_ctrl = NULL;
static can_frame_t g_last_tx_frame;
static uint32_t g_tx_calls = 0U;

static int test_tx_handler(const can_frame_t *frame, can_tx_priority_t priority, void *ctx) {
    (void)priority;
    (void)ctx;
    if (frame) {
        g_last_tx_frame = *frame;
        g_tx_calls++;
        if (g_tx_ctrl) {
            int rc = g_tx_ctrl->ops->transmit(g_tx_ctrl, frame);
            extern int virt_can_poll_rx(can_controller_t *ctrl, can_frame_t *out_frame);
            can_frame_t drained;
            (void)virt_can_poll_rx(g_tx_ctrl, &drained);
            return rc;
        }
    }
    return 0;
}

static bh_status_t bridge_ipc_call(void *ctx,
                                   const bh_can_rpc_req_t *req,
                                   bh_can_rpc_resp_t *resp,
                                   uint32_t timeout_ms) {
    (void)timeout_ms;
    mock_can_bus_ctx_t *b = (mock_can_bus_ctx_t *)ctx;
    if (!b || !req || !resp) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (b->service_down) {
        return BH_ERR_CHANNEL_CLOSED;
    }
    if (b->inject_timeout) {
        return BH_ERR_TIMEOUT;
    }
    can_ipc_request_t svc_req;
    can_ipc_response_t svc_resp;
    memset(&svc_req, 0, sizeof(svc_req));
    svc_req.op = req->op;
    svc_req.client_id = req->client_id;
    if (req->op == CAN_IPC_OP_SUBSCRIBE_FILTER) {
        svc_req.subscribe.filter = req->subscribe.filter;
    } else if (req->op == CAN_IPC_OP_UNSUBSCRIBE_FILTER) {
        svc_req.unsubscribe.filter = req->unsubscribe.filter;
    } else if (req->op == CAN_IPC_OP_TRANSMIT_FRAME) {
        svc_req.transmit.frame = req->transmit.frame;
        svc_req.transmit.priority = (can_tx_priority_t)req->transmit.priority;
    } else if (req->op == CAN_IPC_OP_QUERY_STATS || req->op == CAN_IPC_OP_QUERY_STATE) {
        svc_req.query.controller_id = req->query.controller_id;
    }
    int rc = can_service_handle_request(&b->caller, &svc_req, &svc_resp);
    (void)rc;
    memset(resp, 0, sizeof(*resp));
    resp->status = svc_resp.status;
    if (req->op == CAN_IPC_OP_REGISTER_CLIENT) {
        resp->register_res.client_id = svc_resp.register_res.client_id;
    } else if (req->op == CAN_IPC_OP_QUERY_STATS) {
        memcpy(&resp->stats.stats, &svc_resp.stats.stats, sizeof(resp->stats.stats));
    } else if (req->op == CAN_IPC_OP_QUERY_STATE && resp->status == 0 && b->ctrl) {
        resp->state.state = (bh_can_ctrl_state_t)b->ctrl->state;
    }
    return BH_OK;
}

static const bh_can_transport_ops_t g_bridge_ops = {
    .call = bridge_ipc_call,
};

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t va = *(const uint64_t *)a;
    uint64_t vb = *(const uint64_t *)b;
    return (va > vb) - (va < vb);
}

int main(void) {
    /* 1. Native IPC adapter fails closed when no endpoint cap/transport is bound */
    assert(bh_can_native_ipc_init(NULL, 0U) == BH_ERR_INVALID_ARGUMENT);
    assert(bh_can_native_ipc_init(NULL, 400U) == BH_ERR_NOT_SUPPORTED);
    const bh_can_transport_ops_t *native_ops = bh_can_native_ipc_transport();
    assert(native_ops != NULL && native_ops->call != NULL);
    bh_can_rpc_req_t dummy_req;
    bh_can_rpc_resp_t dummy_resp;
    memset(&dummy_req, 0, sizeof(dummy_req));
    memset(&dummy_resp, 0, sizeof(dummy_resp));
    assert(native_ops->call(NULL, &dummy_req, &dummy_resp, 10U) == BH_ERR_NOT_SUPPORTED);

    /* 2. Init argument validation */
    bh_can_client_t bad_client;
    bh_can_rx_slot_t rx_ring[4];
    assert(bh_can_client_init(NULL, &g_bridge_ops, NULL, rx_ring, 4U, 50U) == BH_ERR_INVALID_ARGUMENT);
    assert(bh_can_client_init(&bad_client, &g_bridge_ops, NULL, NULL, 4U, 50U) == BH_ERR_INVALID_ARGUMENT);
    assert(bh_can_client_init(&bad_client, &g_bridge_ops, NULL, rx_ring, 0U, 50U) == BH_ERR_INVALID_ARGUMENT);

    /* 3. Initialize service + virt_can */
    can_service_init();
    assert(virt_can_register() == 0);
    g_tx_ctrl = can_controller_core_get(0U);
    assert(g_tx_ctrl != NULL);
    assert(g_tx_ctrl->ops->start(g_tx_ctrl) == 0);
    assert(can_controller_set_state(g_tx_ctrl, CAN_CTRL_ERROR_ACTIVE) == 0);
    assert(can_controller_set_loopback(g_tx_ctrl, true) == 0);
    can_service_set_tx_handler(test_tx_handler, NULL);

    mock_can_bus_ctx_t ctx = {
        .caller = {
            .caller_id = 10U,
            .rights = CAN_TEST_RIGHT_ALL,
        },
        .ctrl = g_tx_ctrl,
        .service_generation = 1U,
    };

    bh_can_client_t client;
    assert(bh_can_client_init(&client, &g_bridge_ops, &ctx, rx_ring, 4U, 50U) == BH_OK);
    assert(bh_can_client_connect(&client) == BH_OK);
    assert(bh_can_client_register(&client) == BH_OK);
    assert(bh_can_client_select_controller(&client, 0U) == BH_OK);

    /* 4. Subscribe, send, query_state, query_stats, unsubscribe */
    can_filter_t f = { .id = 0x180U, .mask = 0x7FFU };
    assert(bh_can_client_subscribe(&client, &f) == BH_OK);

    can_frame_t tx = {
        .controller_id = 0U,
        .id = 0x180U,
        .kind = CAN_FRAME_DATA,
        .dlc = 4U,
        .data_len = 4U,
        .data = {1, 2, 3, 4},
    };
    assert(bh_can_client_send(&client, &tx, BH_CAN_TX_PRIORITY_REALTIME, 25U) == BH_OK);
    assert(g_tx_calls == 1U);

    bh_can_ctrl_state_t cstate = BH_CAN_CTRL_STOPPED;
    assert(bh_can_client_query_state(&client, &cstate) == BH_OK);
    assert(cstate == BH_CAN_CTRL_ERROR_ACTIVE);

    bh_can_ctrl_stats_t cstats;
    assert(bh_can_client_query_stats(&client, &cstats) == BH_OK);

    /* 5. RX ring delivery and overflow backpressure */
    for (uint32_t i = 0U; i < 4U; i++) {
        tx.data[0] = (uint8_t)i;
        assert(bh_can_client_deliver_rx(&client, &tx, 1000ULL + i) == BH_OK);
    }
    assert(bh_can_client_deliver_rx(&client, &tx, 1005ULL) == BH_ERR_BUFFER_FULL);

    bh_can_client_stats_t kstats;
    bh_can_client_get_client_stats(&client, &kstats);
    assert(kstats.rx_drops_overflow == 1U);

    can_frame_t rx_out;
    uint64_t ts_out = 0U;
    for (uint32_t i = 0U; i < 4U; i++) {
        assert(bh_can_client_recv(&client, &rx_out, &ts_out) == BH_OK);
        assert(rx_out.data[0] == (uint8_t)i);
        assert(ts_out == 1000ULL + i);
    }
    assert(bh_can_client_recv(&client, &rx_out, &ts_out) == BH_ERR_TRY_AGAIN);
    assert(bh_can_client_unsubscribe(&client, &f) == BH_OK);

    /* 6. Timeout handling */
    ctx.inject_timeout = true;
    assert(bh_can_client_send(&client, &tx, BH_CAN_TX_PRIORITY_REALTIME, 10U) == BH_ERR_TIMEOUT);
    ctx.inject_timeout = false;
    bh_can_client_get_client_stats(&client, &kstats);
    assert(kstats.timeouts == 1U);

    /* 7. Unauthorized client rejected */
    mock_can_bus_ctx_t unauth_ctx = ctx;
    unauth_ctx.caller.caller_id = 11U;
    unauth_ctx.caller.rights = 0U;
    bh_can_client_t unauth_client;
    bh_can_rx_slot_t unauth_ring[2];
    assert(bh_can_client_init(&unauth_client, &g_bridge_ops, &unauth_ctx, unauth_ring, 2U, 50U) == BH_OK);
    assert(bh_can_client_connect(&unauth_client) == BH_OK);
    assert(bh_can_client_register(&unauth_client) == BH_OK);
    assert(bh_can_client_select_controller(&unauth_client, 0U) == BH_OK);
    assert(bh_can_client_send(&unauth_client, &tx, BH_CAN_TX_PRIORITY_REALTIME, 10U) == BH_ERR_ACCESS_DENIED);
    assert(bh_can_client_subscribe(&unauth_client, &f) == BH_ERR_ACCESS_DENIED);

    /* 8. Service restart recovery */
    can_service_init();
    can_service_set_tx_handler(test_tx_handler, NULL);
    assert(bh_can_client_handle_service_restart(&client, 2U) == BH_OK);
    assert(client.registered);

    /* 9. Latency micro-benchmark (send) */
    enum { N_SAMPLES = 200 };
    uint64_t send_lat[N_SAMPLES];
    for (int i = 0; i < N_SAMPLES; i++) {
        uint64_t t0 = now_ns();
        assert(bh_can_client_send(&client, &tx, BH_CAN_TX_PRIORITY_REALTIME, 10U) == BH_OK);
        send_lat[i] = now_ns() - t0;
    }
    qsort(send_lat, N_SAMPLES, sizeof(uint64_t), cmp_u64);
    printf("libcan_client_send_ns: p50=%llu p95=%llu p99=%llu sizeof_client=%zu\n",
           (unsigned long long)send_lat[N_SAMPLES / 2],
           (unsigned long long)send_lat[(N_SAMPLES * 95) / 100],
           (unsigned long long)send_lat[(N_SAMPLES * 99) / 100],
           sizeof(bh_can_client_t));

    assert(bh_can_client_release(&client) == BH_OK);
    printf("test_can_client_sdk: PASS\n");
    return 0;
}
