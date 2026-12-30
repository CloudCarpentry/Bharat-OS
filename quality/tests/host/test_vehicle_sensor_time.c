#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "can_service.h"
#include "drivers/sensor/sensor_sample.h"
#include "services/time_sync/time_sync.h"

/* External declarations for sensor_hub & time_sync helpers under test */
extern void sensor_plausibility_reset(void);
extern int sensor_hub_check_plausibility(sensor_sample_t *sample);
extern void sensor_hub_set_time(uint64_t time_ns);
extern int sensor_hub_check_freshness(sensor_sample_t *sample);
extern void sensor_hub_registry_reset(void);
extern int sensor_hub_register(uint32_t sensor_id, sensor_type_t type);
extern int sensor_hub_unregister(uint32_t sensor_id);
extern bool sensor_hub_is_registered(uint32_t sensor_id, sensor_type_t type);

extern void time_sync_reset(void);
extern time_quality_t time_sync_evaluate_quality(const time_sync_status_t *status,
                                                 uint64_t now_ns,
                                                 uint64_t max_age_ns,
                                                 int64_t max_abs_drift_ppb);

static int g_delivered_count = 0;
static uint32_t g_last_client_id = 0;
static void on_can_deliver(uint32_t client_id, const can_frame_t *frame, void *ctx) {
    (void)frame;
    (void)ctx;
    g_delivered_count++;
    g_last_client_id = client_id;
}

static int g_tx_count = 0;
static uint8_t g_last_tx_ctrl = 0xFF;
static int on_can_tx(const can_frame_t *frame, can_tx_priority_t priority, void *ctx) {
    (void)priority;
    (void)ctx;
    g_tx_count++;
    g_last_tx_ctrl = frame->controller_id;
    return 0;
}

static void test_can_service(void) {
    can_service_init();
    can_service_set_tx_handler(on_can_tx, NULL);

    can_ipc_caller_t admin = {
        .caller_id = 100u,
        .rights = CAN_RIGHT_SUBSCRIBE | CAN_RIGHT_TX | CAN_RIGHT_GATEWAY | CAN_RIGHT_LOOPBACK | CAN_RIGHT_DIAG
    };
    can_ipc_caller_t limited = {
        .caller_id = 200u,
        .rights = CAN_RIGHT_SUBSCRIBE | CAN_RIGHT_TX
    };
    can_ipc_caller_t sub_only = {
        .caller_id = 300u,
        .rights = CAN_RIGHT_SUBSCRIBE
    };
    can_ipc_caller_t no_id = { .caller_id = 0u, .rights = admin.rights };

    can_ipc_request_t req;
    can_ipc_response_t resp;

    /* Missing/zero caller identity must be rejected */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_REGISTER_CLIENT;
    assert(can_service_handle_request(NULL, &req, &resp) == -1);
    assert(can_service_handle_request(&no_id, &req, &resp) == -1);

    /* Unregistered caller must be rejected */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_SUBSCRIBE_FILTER;
    req.client_id = 999u;
    req.subscribe.filter.id = 0x123u;
    req.subscribe.filter.mask = 0x7FFu;
    assert(can_service_handle_request(&admin, &req, &resp) == -1);

    /* Register clients bound to their envelope caller_id */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_REGISTER_CLIENT;
    assert(can_service_handle_request(&admin, &req, &resp) == 0);
    uint32_t cid_admin = resp.register_res.client_id;
    assert(cid_admin != 0u);
    /* Duplicate registration by same owner rejected */
    assert(can_service_handle_request(&admin, &req, &resp) == -1);

    assert(can_service_handle_request(&limited, &req, &resp) == 0);
    uint32_t cid_limited = resp.register_res.client_id;
    assert(cid_limited != 0u && cid_limited != cid_admin);

    assert(can_service_handle_request(&sub_only, &req, &resp) == 0);
    uint32_t cid_sub = resp.register_res.client_id;
    assert(cid_sub != 0u && cid_sub != cid_admin && cid_sub != cid_limited);

    /* Impersonation: limited client tries to act as admin by setting req.client_id */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_SUBSCRIBE_FILTER;
    req.client_id = cid_admin;
    req.subscribe.filter.id = 0x120u;
    req.subscribe.filter.mask = 0x7F0u;
    assert(can_service_handle_request(&limited, &req, &resp) == -1);

    /* Missing rights: limited client cannot install gateway rule, set loopback, or query diag */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_INSTALL_GATEWAY_RULE;
    req.client_id = cid_limited;
    req.gateway.src_controller_id = 0u;
    req.gateway.dst_controller_id = 1u;
    req.gateway.filter.id = 0x120u;
    req.gateway.filter.mask = 0x7F0u;
    assert(can_service_handle_request(&limited, &req, &resp) == -1);

    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_SET_LOOPBACK;
    req.client_id = cid_limited;
    req.loopback.controller_id = 0u;
    req.loopback.enable = true;
    assert(can_service_handle_request(&limited, &req, &resp) == -1);

    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_QUERY_STATS;
    req.query.controller_id = 0u;
    assert(can_service_handle_request(&limited, &req, &resp) == -1);

    /* Subscribe-only client cannot transmit */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_TRANSMIT_FRAME;
    req.client_id = cid_sub;
    req.transmit.frame.id = 0x123u;
    req.transmit.frame.controller_id = 0u;
    req.transmit.frame.data_len = 8u;
    req.transmit.frame.dlc = 8u;
    assert(can_service_handle_request(&sub_only, &req, &resp) == -1);

    /* Admin subscribes to 0x120..0x12F (client_id=0 uses envelope-bound identity) */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_SUBSCRIBE_FILTER;
    req.subscribe.filter.id = 0x120u;
    req.subscribe.filter.mask = 0x7F0u;
    assert(can_service_handle_request(&admin, &req, &resp) == 0);

    /* Reject malformed classic CAN frame (data_len > 8) and invalid ID (> 0x7FF) */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_TRANSMIT_FRAME;
    req.client_id = cid_admin;
    req.transmit.frame.id = 0x123u;
    req.transmit.frame.controller_id = 0u;
    req.transmit.frame.is_fd = false;
    req.transmit.frame.data_len = 12u;
    req.transmit.frame.dlc = 12u;
    assert(can_service_handle_request(&admin, &req, &resp) == -1);

    req.transmit.frame.data_len = 8u;
    req.transmit.frame.dlc = 8u;
    req.transmit.frame.id = 0x900u; /* exceeds 11-bit standard CAN ID */
    assert(can_service_handle_request(&admin, &req, &resp) == -1);

    /* Valid TX succeeds and updates diagnostics */
    g_tx_count = 0;
    req.transmit.frame.id = 0x123u;
    assert(can_service_handle_request(&admin, &req, &resp) == 0);
    assert(g_tx_count == 1);

    /* Matching RX delivers to subscribed client; non-matching does not */
    g_delivered_count = 0;
    assert(can_subs_dispatch_rx(&req.transmit.frame, on_can_deliver, NULL) == 1);
    assert(g_delivered_count == 1 && g_last_client_id == cid_admin);

    can_frame_t other = req.transmit.frame;
    other.id = 0x300u;
    assert(can_subs_dispatch_rx(&other, on_can_deliver, NULL) == 0);

    /* Gateway rule rejects self-loop and forwards matching frames to dst controller */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_INSTALL_GATEWAY_RULE;
    req.client_id = cid_admin;
    req.gateway.src_controller_id = 0u;
    req.gateway.dst_controller_id = 0u;
    req.gateway.filter.id = 0x120u;
    req.gateway.filter.mask = 0x7F0u;
    assert(can_service_handle_request(&admin, &req, &resp) == -1);

    req.gateway.dst_controller_id = 1u;
    assert(can_service_handle_request(&admin, &req, &resp) == 0);
    g_tx_count = 0;
    g_last_tx_ctrl = 0xFF;
    assert(can_gateway_forward(&other, on_can_tx, NULL) == 0);
    can_frame_t fwd = other;
    fwd.id = 0x125u;
    assert(can_gateway_forward(&fwd, on_can_tx, NULL) == 1);
    assert(g_tx_count == 1 && g_last_tx_ctrl == 1u);

    /* No loopback without a backend that supports it, see test_can_loopback() */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_SET_LOOPBACK;
    req.loopback.controller_id = 0u;
    req.loopback.enable = true;
    assert(can_service_handle_request(&admin, &req, &resp) == -1);

    /* Query stats reflects recorded TX frame */
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_QUERY_STATS;
    req.query.controller_id = 0u;
    assert(can_service_handle_request(&admin, &req, &resp) == 0);
    assert(resp.stats.stats.tx_frames == 1u);

    /* Diagnostics state tracking */
    assert(can_diag_set_state(0u, CAN_CTRL_BUS_OFF) == 0);
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_QUERY_STATE;
    req.query.controller_id = 0u;
    assert(can_service_handle_request(&admin, &req, &resp) == 0);
    assert(resp.state.state == CAN_CTRL_BUS_OFF);

    printf("PASS: test_can_service\n");
}

typedef struct {
    int result; /* of switching loopback */
    int calls;
    uint8_t controller_id;
    bool enabled;
} loopback_backend_t;

static int backend_loopback(uint8_t controller_id, bool enabled, void *ctx) {
    loopback_backend_t *backend = ctx;
    backend->calls++;
    if (backend->result == 0) {
        backend->controller_id = controller_id;
        backend->enabled = enabled;
    }
    return backend->result;
}

static int backend_receive(can_frame_t *frame, void *ctx) {
    (void)frame;
    (void)ctx;
    return 0;
}

static int backend_state(uint8_t controller_id, can_controller_state_t *state, void *ctx) {
    (void)controller_id;
    (void)state;
    (void)ctx;
    return -1;
}

static int backend_stats(uint8_t controller_id, can_controller_stats_t *stats, void *ctx) {
    (void)controller_id;
    (void)stats;
    (void)ctx;
    return -1;
}

static int switch_loopback(uint64_t caller_id, uint32_t rights, uint8_t controller_id, bool enable) {
    const can_ipc_caller_t caller = {.caller_id = caller_id, .rights = rights};
    can_ipc_request_t req;
    can_ipc_response_t resp;
    memset(&req, 0, sizeof(req));
    memset(&resp, 0, sizeof(resp));
    req.op = CAN_IPC_OP_SET_LOOPBACK;
    req.loopback.controller_id = controller_id;
    req.loopback.enable = enable;
    const int result = can_service_handle_request(&caller, &req, &resp);
    assert(resp.status == result);
    return result;
}

static void register_caller(uint64_t caller_id, uint32_t rights) {
    const can_ipc_caller_t caller = {.caller_id = caller_id, .rights = rights};
    can_ipc_request_t req;
    can_ipc_response_t resp;
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_REGISTER_CLIENT;
    assert(can_service_handle_request(&caller, &req, &resp) == 0);
}

/* Who may switch loopback, and whether the backend did it, are different questions */
static void test_can_loopback(void) {
    const uint64_t allowed = 1u, denied = 2u, unknown = 3u;
    const uint32_t rights = CAN_RIGHT_TX | CAN_RIGHT_LOOPBACK;
    loopback_backend_t state = {0};
    can_service_backend_ops_t ops = {
        .transmit = on_can_tx,
        .receive = backend_receive,
        .get_state = backend_state,
        .get_stats = backend_stats,
        .set_loopback = backend_loopback,
        .context = &state,
    };
    can_service_init();
    register_caller(allowed, rights);
    register_caller(denied, CAN_RIGHT_TX);

    /* No backend, and one that can only transmit */
    assert(switch_loopback(allowed, rights, 0u, true) == -1);
    can_service_set_tx_handler(on_can_tx, NULL);
    assert(switch_loopback(allowed, rights, 0u, true) == -1);
    ops.set_loopback = NULL;
    assert(can_service_bind_backend(&ops) == -1);
    assert(switch_loopback(allowed, rights, 0u, true) == -1);
    ops.set_loopback = backend_loopback;
    assert(can_service_bind_backend(&ops) == 0 && state.calls == 0);

    /* The backend is not even asked for who may not, or for a controller that does not exist */
    assert(switch_loopback(denied, CAN_RIGHT_TX, 0u, true) == -1);
    assert(switch_loopback(denied, rights, 0u, true) == -1); /* registered without the right */
    assert(switch_loopback(allowed, CAN_RIGHT_TX, 0u, true) == -1);
    assert(switch_loopback(unknown, rights, 0u, true) == -1);
    assert(switch_loopback(allowed, rights, CAN_CTRL_MAX_CONTROLLERS, true) == -1);
    assert(state.calls == 0);

    /* It is asked and fails: the client gets its error */
    state.result = -7;
    assert(switch_loopback(allowed, rights, 1u, true) == -7);
    assert(state.calls == 1 && !state.enabled);

    /* It does it, on and off */
    state.result = 0;
    assert(switch_loopback(allowed, rights, 1u, true) == 0);
    assert(state.calls == 2 && state.enabled && state.controller_id == 1u);
    assert(switch_loopback(allowed, rights, 1u, false) == 0);
    assert(state.calls == 3 && !state.enabled);

    printf("PASS: test_can_loopback\n");
}

static void test_sensor_hub(void) {
    sensor_plausibility_reset();
    sensor_hub_registry_reset();

    assert(sensor_hub_register(1u, SENSOR_TYPE_WHEEL_SPEED) == 0);
    assert(sensor_hub_register(1u, SENSOR_TYPE_WHEEL_SPEED) == -1); /* duplicate */
    assert(sensor_hub_is_registered(1u, SENSOR_TYPE_WHEEL_SPEED) == true);
    assert(sensor_hub_unregister(1u) == 0);
    assert(sensor_hub_is_registered(1u, SENSOR_TYPE_WHEEL_SPEED) == false);

    sensor_sample_t s;
    memset(&s, 0, sizeof(s));
    s.type = SENSOR_TYPE_WHEEL_SPEED;
    s.sensor_id = 0u;
    s.value_count = 1u;

    /* Valid baseline speed */
    s.values[0] = 40.0f;
    assert(sensor_hub_check_plausibility(&s) == 0 && s.plausible == true);

    /* NaN, +Inf, -Inf, and negative wheel speed MUST be rejected */
    s.values[0] = NAN;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);
    s.values[0] = INFINITY;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);
    s.values[0] = -INFINITY;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);
    s.values[0] = -5.0f;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);

    /* Spike (> 50 km/h jump) rejected AND must NOT poison baseline (40.0) */
    s.values[0] = 200.0f;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);
    s.values[0] = 45.0f; /* close to 40.0 baseline -> accepted */
    assert(sensor_hub_check_plausibility(&s) == 0 && s.plausible == true);

    /* Empty or out-of-bounds value_count rejected */
    s.value_count = 0u;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);
    s.value_count = 9u;
    assert(sensor_hub_check_plausibility(&s) == -1 && s.plausible == false);

    /* Freshness: rejects stale AND future timestamps */
    sensor_hub_set_time(500000000ULL);
    s.timestamp_ns = 450000000ULL; /* 50ms old -> fresh */
    assert(sensor_hub_check_freshness(&s) == 0 && s.stale == false);
    s.timestamp_ns = 300000000ULL; /* 200ms old -> stale */
    assert(sensor_hub_check_freshness(&s) == -1 && s.stale == true);
    s.timestamp_ns = 600000000ULL; /* 100ms in the future -> rejected */
    assert(sensor_hub_check_freshness(&s) == -1 && s.stale == true);

    printf("PASS: test_sensor_hub\n");
}

static void test_time_sync(void) {
    time_sync_reset();
    time_sync_status_t st;

    /* Baseline starting at timestamp 0 must be accepted as LOCAL */
    assert(time_sync_update_reference(0ULL, 0ULL) == 0);
    assert(time_sync_get_status(&st) == 0);
    assert(st.quality == TIME_QUALITY_LOCAL);

    /* Non-monotonic / duplicate local timestamp rejected without corrupting baseline */
    assert(time_sync_update_reference(2000000000ULL, 0ULL) == -1);
    assert(time_sync_get_status(&st) == 0);
    assert(st.quality == TIME_QUALITY_LOCAL);

    /* +1000 ppm (1,000,000 ppb) drift over 1 second */
    assert(time_sync_update_reference(1001000000ULL, 1000000000ULL) == 0);
    assert(time_sync_get_status(&st) == 0);
    assert(st.quality == TIME_QUALITY_DISCIPLINED);
    assert(st.monotonic_ns == 1000000000ULL);
    assert(st.estimated_drift_ppb == 1000000LL);

    /* Large jump (~20 seconds) must NOT overflow 64-bit math */
    assert(time_sync_update_reference(31001000000ULL, 11000000000ULL) == 0);
    assert(time_sync_get_status(&st) == 0);
    assert(st.quality == TIME_QUALITY_DISCIPLINED);
    assert(st.estimated_drift_ppb == 2000000000LL);

    /* Quality evaluator handles fresh, stale holdover, and excessive drift */
    assert(time_sync_evaluate_quality(&st, 11050000000ULL, 100000000ULL, 3000000000LL) == TIME_QUALITY_DISCIPLINED);
    assert(time_sync_evaluate_quality(&st, 11200000000ULL, 100000000ULL, 3000000000LL) == TIME_QUALITY_LOCAL);
    assert(time_sync_evaluate_quality(&st, 11050000000ULL, 100000000ULL, 500000000LL) == TIME_QUALITY_LOCAL);
    assert(time_sync_evaluate_quality(&st, 10000000000ULL, 100000000ULL, 3000000000LL) == TIME_QUALITY_UNSYNCED);

    printf("PASS: test_time_sync\n");
}

int main(void) {
    test_can_service();
    test_can_loopback();
    test_sensor_hub();
    test_time_sync();
    printf("All vehicle, sensor, and time sync tests passed!\n");
    return 0;
}
