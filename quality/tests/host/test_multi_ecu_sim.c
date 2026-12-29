#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "automotive_demo/multi_ecu.h"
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
    bool service_down;
} sim_bus_endpoint_t;

static can_controller_t *g_sim_ctrl = NULL;
typedef struct {
    uint32_t client_id;
    bh_can_client_t *client;
} sim_subscriber_t;

static sim_subscriber_t g_subscribers[CAN_SVC_MAX_CLIENTS];
static uint32_t g_subscriber_count;
static uint64_t g_sim_clock_us = 1000000ULL;
static uint32_t g_total_bus_frames = 0U;

static void add_subscriber(bh_can_client_t *client) {
    assert(client != NULL && client->client_id != 0U);
    for (uint32_t i = 0U; i < g_subscriber_count; ++i) {
        if (g_subscribers[i].client_id == client->client_id) {
            g_subscribers[i].client = client;
            return;
        }
    }
    assert(g_subscriber_count < CAN_SVC_MAX_CLIENTS);
    g_subscribers[g_subscriber_count++] = (sim_subscriber_t) {
        .client_id = client->client_id,
        .client = client,
    };
}

static void deliver_to_subscriber(uint32_t client_id, const can_frame_t *frame, void *ctx) {
    (void)ctx;
    for (uint32_t i = 0U; i < g_subscriber_count; ++i) {
        if (g_subscribers[i].client_id == client_id) {
            (void)bh_can_client_deliver_rx(g_subscribers[i].client, frame, g_sim_clock_us);
            return;
        }
    }
}

static int sim_bus_tx_handler(const can_frame_t *frame, can_tx_priority_t priority, void *ctx) {
    (void)priority;
    (void)ctx;
    if (!frame || !g_sim_ctrl) {
        return -1;
    }
    if (g_sim_ctrl->state == CAN_CTRL_BUS_OFF) {
        return -2;
    }
    int rc = g_sim_ctrl->ops->transmit(g_sim_ctrl, frame);
    if (rc != 0) {
        return rc;
    }
    extern int virt_can_poll_rx(can_controller_t *ctrl, can_frame_t *out_frame);
    can_frame_t drained;
    (void)virt_can_poll_rx(g_sim_ctrl, &drained);
    g_total_bus_frames++;
    (void)can_subs_dispatch_rx(frame, deliver_to_subscriber, NULL);
    return 0;
}

static bh_status_t sim_ipc_call(void *ctx,
                                const bh_can_rpc_req_t *req,
                                bh_can_rpc_resp_t *resp,
                                uint32_t timeout_ms) {
    (void)timeout_ms;
    sim_bus_endpoint_t *ep = (sim_bus_endpoint_t *)ctx;
    if (!ep || !req || !resp) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (ep->service_down) {
        return BH_ERR_CHANNEL_CLOSED;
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
    int rc = can_service_handle_request(&ep->caller, &svc_req, &svc_resp);
    (void)rc;
    memset(resp, 0, sizeof(*resp));
    resp->status = svc_resp.status;
    if (req->op == CAN_IPC_OP_REGISTER_CLIENT) {
        resp->register_res.client_id = svc_resp.register_res.client_id;
    } else if (req->op == CAN_IPC_OP_QUERY_STATS) {
        memcpy(&resp->stats.stats, &svc_resp.stats.stats, sizeof(resp->stats.stats));
    } else if (req->op == CAN_IPC_OP_QUERY_STATE && resp->status == 0 && ep->ctrl) {
        resp->state.state = (bh_can_ctrl_state_t)ep->ctrl->state;
    }
    return BH_OK;
}

static const bh_can_transport_ops_t g_sim_ops = {
    .call = sim_ipc_call,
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
    can_service_init();
    assert(virt_can_register() == 0);
    g_sim_ctrl = can_controller_core_get(0U);
    assert(g_sim_ctrl != NULL);
    assert(g_sim_ctrl->ops->start(g_sim_ctrl) == 0);
    assert(can_controller_set_state(g_sim_ctrl, CAN_CTRL_ERROR_ACTIVE) == 0);
    assert(can_controller_set_loopback(g_sim_ctrl, true) == 0);
    can_service_set_tx_handler(sim_bus_tx_handler, NULL);

    sim_bus_endpoint_t ep_bat = { .caller = {1U, CAN_TEST_RIGHT_ALL}, .ctrl = g_sim_ctrl };
    sim_bus_endpoint_t ep_mot = { .caller = {2U, CAN_TEST_RIGHT_ALL}, .ctrl = g_sim_ctrl };
    sim_bus_endpoint_t ep_thm = { .caller = {3U, CAN_TEST_RIGHT_ALL}, .ctrl = g_sim_ctrl };
    sim_bus_endpoint_t ep_dgn = { .caller = {4U, CAN_TEST_RIGHT_ALL}, .ctrl = g_sim_ctrl };
    sim_bus_endpoint_t ep_mon = { .caller = {5U, CAN_TEST_RIGHT_ALL}, .ctrl = g_sim_ctrl };

    bh_ev_battery_ecu_t bat;
    bh_ev_motor_ecu_t mot;
    bh_ev_thermal_ecu_t thm;
    bh_ev_diag_ecu_t dgn;
    bh_ev_central_monitor_t mon;

    assert(bh_ev_battery_ecu_init(&bat, &g_sim_ops, &ep_bat, 0U) == BH_OK);
    assert(bh_ev_motor_ecu_init(&mot, &g_sim_ops, &ep_mot, 0U) == BH_OK);
    assert(bh_ev_thermal_ecu_init(&thm, &g_sim_ops, &ep_thm, 0U) == BH_OK);
    assert(bh_ev_diag_ecu_init(&dgn, &g_sim_ops, &ep_dgn, 0U, &bat, &thm) == BH_OK);
    add_subscriber(&dgn.client);
    assert(bh_ev_central_monitor_init(&mon, &g_sim_ops, &ep_mon, 0U, 100000ULL) == BH_OK);
    add_subscriber(&mon.client);

    /* Nominal multi-ECU telemetry & signal decode */
    enum { LAT_SAMPLES = 100 };
    uint64_t frame_lat[LAT_SAMPLES];
    for (uint32_t i = 0U; i < LAT_SAMPLES; i++) {
        g_sim_clock_us += 10000ULL;
        uint64_t t0 = now_ns();
        assert(bh_ev_battery_ecu_step(&bat, i) == BH_OK);
        assert(bh_ev_motor_ecu_step(&mot, i) == BH_OK);
        assert(bh_ev_thermal_ecu_step(&thm, i) == BH_OK);
        assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
        frame_lat[i] = now_ns() - t0;
    }
    bh_ev_monitor_health_t h0 = bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us);
    if (h0 != BH_EV_HEALTH_OK) {
        fprintf(stderr, "diag: h=%d rx=%u dec=%u mal=%u ovf=%u bat=%d mot=%d thm=%d\n",
                (int)h0, mon.frames_received, mon.signals_decoded, mon.malformed_frames,
                mon.queue_overflows, mon.battery_seen, mon.motor_seen, mon.thermal_seen);
    }
    assert(h0 == BH_EV_HEALTH_OK);

    /* Verify decoded signal values */
    const bh_vehicle_signal_sample_t *sample = NULL;
    assert(bh_vehicle_signal_store_get(&mon.catalogue, &mon.store,
                                       BH_VEHICLE_SIGNAL_ID_BATTERYTELEMETRY_STATEOFCHARGE,
                                       g_sim_clock_us, &sample) == BH_OK);
    assert(sample != NULL && sample->validity == BH_VEHICLE_SIGNAL_VALID &&
           sample->value_numerator == 82 && sample->value_denominator == 1U);

    /* ISO-TP multi-frame UDS 0x22 (VIN 0xF190 = 17 bytes) & 0x19 DTC */
    uint64_t uds_lat[20];
    for (int i = 0; i < 20; i++) {
        g_sim_clock_us += 5000ULL;
        uint64_t t0 = now_ns();
        assert(bh_ev_diag_ecu_query_did(&dgn, 0xF190U, g_sim_clock_us, 16U) == BH_OK);
        uds_lat[i] = now_ns() - t0;
        assert(dgn.last_response_len == 20U);
        assert(dgn.last_response[0] == 0x62U);
    }
    assert(bh_ev_diag_ecu_query_did(&dgn, 0xD001U, g_sim_clock_us, 8U) == BH_OK);
    assert(dgn.last_response_len == 7U);
    assert(bh_ev_diag_ecu_query_dtcs(&dgn, 0x08U, g_sim_clock_us, 8U) == BH_OK);
    assert(dgn.last_response[0] == 0x59U);

    /* Negative response (unsupported DID) */
    assert(bh_ev_diag_ecu_query_did(&dgn, 0xFFFFU, g_sim_clock_us, 8U) == BH_OK);
    assert(dgn.last_response[0] == 0x7FU);
    assert(dgn.negative_responses == 1U);

    /* Fault 1 & 2: Missing ECU & Stale signal */
    bat.online = false;
    g_sim_clock_us += 200000ULL;
    assert(bh_ev_motor_ecu_step(&mot, 101U) == BH_OK);
    assert(bh_ev_thermal_ecu_step(&thm, 101U) == BH_OK);
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us) == BH_EV_HEALTH_DEGRADED_STALE);

    /* Fault 7: ECU restart */
    assert(bh_ev_battery_ecu_restart(&bat) == BH_OK);
    assert(bat.restart_count == 1U);
    g_sim_clock_us += 10000ULL;
    assert(bh_ev_battery_ecu_step(&bat, 102U) == BH_OK);
    assert(bh_ev_motor_ecu_step(&mot, 102U) == BH_OK);
    assert(bh_ev_thermal_ecu_step(&thm, 102U) == BH_OK);
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us) == BH_EV_HEALTH_OK);

    /* Fault 3: Malformed frame */
    bat.inject_malformed = true;
    assert(bh_ev_battery_ecu_step(&bat, 103U) == BH_OK);
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(mon.malformed_frames > 0U);
    assert(bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us) == BH_EV_HEALTH_FAULT_MALFORMED);
    bat.inject_malformed = false;
    mon.malformed_frames = 0U;

    /* Fault 4: RX queue overflow */
    can_frame_t flood = { .controller_id = 0U, .id = BH_EV_CAN_ID_MOTOR, .kind = CAN_FRAME_DATA, .dlc = 8U, .data_len = 8U };
    for (uint32_t i = 0U; i < BH_EV_MONITOR_RX_RING_CAP + 4U; i++) {
        (void)bh_can_client_deliver_rx(&mon.client, &flood, g_sim_clock_us);
    }
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(mon.queue_overflows > 0U);
    assert(bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us) == BH_EV_HEALTH_FAULT_OVERFLOW);
    mon.queue_overflows = 0U;
    mon.client.stats.rx_drops_overflow = 0U;

    /* Fault 5 & 6: Controller bus-off & recovery */
    extern void virt_can_force_bus_off(can_controller_t *ctrl);
    virt_can_force_bus_off(g_sim_ctrl);
    assert(can_controller_set_state(g_sim_ctrl, CAN_CTRL_BUS_OFF) == 0);
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us) == BH_EV_HEALTH_FAULT_BUS_OFF);
    assert(g_sim_ctrl->ops->recover_bus(g_sim_ctrl) == 0);
    assert(can_controller_set_state(g_sim_ctrl, CAN_CTRL_ERROR_ACTIVE) == 0);
    g_sim_clock_us += 10000ULL;
    assert(bh_ev_battery_ecu_step(&bat, 104U) == BH_OK);
    assert(bh_ev_motor_ecu_step(&mot, 104U) == BH_OK);
    assert(bh_ev_thermal_ecu_step(&thm, 104U) == BH_OK);
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(bh_ev_central_monitor_evaluate_health(&mon, g_sim_clock_us) == BH_EV_HEALTH_OK);

    /* Fault 8: Diagnostic timeout */
    dgn.online = false;
    assert(bh_ev_diag_ecu_query_did(&dgn, 0xF190U, g_sim_clock_us, 8U) == BH_ERR_TIMEOUT);
    assert(dgn.timeouts == 1U);
    dgn.online = true;

    /* Fault 9: Unauthorized client access */
    sim_bus_endpoint_t ep_unauth = { .caller = {7U, 0U}, .ctrl = g_sim_ctrl };
    bh_ev_battery_ecu_t unauth_bat;
    assert(bh_ev_battery_ecu_init(&unauth_bat, &g_sim_ops, &ep_unauth, 0U) == BH_OK);
    assert(bh_ev_battery_ecu_step(&unauth_bat, 0U) == BH_ERR_ACCESS_DENIED);

    /* Fault 10: Service restart */
    ep_mon.service_down = true;
    assert(bh_can_client_query_state(&mon.client, &(bh_can_ctrl_state_t){0}) == BH_ERR_CHANNEL_CLOSED);
    ep_mon.service_down = false;
    can_service_init();
    can_service_set_tx_handler(sim_bus_tx_handler, NULL);
    memset(g_subscribers, 0, sizeof(g_subscribers));
    assert(bh_can_client_handle_service_restart(&mon.client, 2U) == BH_OK);
    add_subscriber(&mon.client);
    assert(bh_can_client_handle_service_restart(&bat.client, 2U) == BH_OK);
    assert(mon.client.registered && bat.client.registered);

    /* Fault 11: Duplicate / out-of-order battery frame */
    assert(bh_ev_battery_ecu_step(&bat, 105U) == BH_OK);
    assert(bh_ev_battery_ecu_step(&bat, 105U) == BH_OK);
    assert(bh_ev_central_monitor_process_rx(&mon, g_sim_clock_us) == BH_OK);
    assert(mon.duplicate_or_ooo_frames > 0U);

    qsort(frame_lat, LAT_SAMPLES, sizeof(uint64_t), cmp_u64);
    qsort(uds_lat, 20, sizeof(uint64_t), cmp_u64);

    char mon_json[512];
    bh_ev_central_monitor_format_json(&mon, g_sim_clock_us, mon_json, sizeof(mon_json));

    printf("{\n"
           "  \"status\": \"HOST_PASS\",\n"
           "  \"simulated\": true,\n"
           "  \"read_only\": true,\n"
           "  \"bus_frames_total\": %u,\n"
           "  \"footprint_bytes\": {\n"
           "    \"libcan_client\": %zu,\n"
           "    \"ecu_battery\": %zu,\n"
           "    \"ecu_motor\": %zu,\n"
           "    \"ecu_thermal\": %zu,\n"
           "    \"ecu_diag\": %zu,\n"
           "    \"central_monitor\": %zu,\n"
           "    \"signal_catalogue_entries\": %u\n"
           "  },\n"
           "  \"latency_ns\": {\n"
           "    \"multi_ecu_cycle_p50\": %llu,\n"
           "    \"multi_ecu_cycle_p95\": %llu,\n"
           "    \"multi_ecu_cycle_p99\": %llu,\n"
           "    \"isotp_uds_multiframe_p50\": %llu,\n"
           "    \"isotp_uds_multiframe_p95\": %llu,\n"
           "    \"isotp_uds_multiframe_p99\": %llu\n"
           "  },\n"
           "  \"monitor_snapshot\": %s\n"
           "}\n",
           g_total_bus_frames,
           sizeof(bh_can_client_t),
           sizeof(bh_ev_battery_ecu_t),
           sizeof(bh_ev_motor_ecu_t),
           sizeof(bh_ev_thermal_ecu_t),
           sizeof(bh_ev_diag_ecu_t),
           sizeof(bh_ev_central_monitor_t),
           (unsigned)bh_vehicle_signal_generated_definition_count,
           (unsigned long long)frame_lat[LAT_SAMPLES / 2],
           (unsigned long long)frame_lat[(LAT_SAMPLES * 95) / 100],
           (unsigned long long)frame_lat[(LAT_SAMPLES * 99) / 100],
           (unsigned long long)uds_lat[10],
           (unsigned long long)uds_lat[19],
           (unsigned long long)uds_lat[19],
           mon_json);

    return 0;
}
