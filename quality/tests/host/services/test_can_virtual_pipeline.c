#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "can_service.h"
#include "drivers/can/virt_can.h"
#include "stack/can/isotp.h"
#include "stack/can/uds.h"
#include <bharat/vehicle/bh_vehicle_signals.h>
#include "vehicle_signal_catalogue.h"

typedef struct {
    can_ipc_caller_t caller;
    uint32_t client_id;
} isotp_client_t;

typedef struct {
    can_controller_t *controller;
    uint8_t ecu_rx_buffer[64];
    uint8_t client_rx_buffer[64];
    uint8_t uds_response[64];
    uint32_t uds_response_length;
    bool uds_dispatched;
    bh_status_t uds_status;
    bh_uds_error_t uds_error;
    bh_uds_context_t uds_context;
    bh_uds_did_registry_t did_registry;
    bh_uds_did_t did_entries[1];
    bh_uds_dtc_registry_t dtc_registry;
    bh_uds_dtc_t dtc_entries[1];
    bh_isotp_session_t ecu_isotp;
    bh_isotp_session_t client_isotp;
    isotp_client_t ecu_tx;
    isotp_client_t client_tx;
} diagnostic_demo_t;

static int backend_transmit(const can_frame_t *frame,
                            can_tx_priority_t priority,
                            void *context) {
    (void)priority;
    can_controller_t *controller = (can_controller_t *)context;
    if (!frame || !controller || frame->controller_id != controller->controller_id) {
        return -1;
    }
    if (!controller->ops->transmit) {
        return -1;
    }
    int result = controller->ops->transmit(controller, frame);
    if (result == 0) {
        controller->stats.tx_frames++;
    } else {
        controller->stats.tx_drops++;
    }
    return result;
}

static int backend_receive(can_frame_t *out_frame, void *context) {
    can_controller_t *controller = (can_controller_t *)context;
    if (!controller || !out_frame) {
        return -1;
    }
    return virt_can_poll_rx(controller, out_frame) == 0 ? 1 : 0;
}

static int backend_get_state(uint8_t controller_id,
                             can_controller_state_t *out_state,
                             void *context) {
    can_controller_t *controller = (can_controller_t *)context;
    if (!controller || controller_id != controller->controller_id ||
        !controller->ops->get_state) {
        return -1;
    }
    return controller->ops->get_state(controller, out_state);
}

static int backend_get_stats(uint8_t controller_id,
                             can_controller_stats_t *out_stats,
                             void *context) {
    can_controller_t *controller = (can_controller_t *)context;
    if (!controller || controller_id != controller->controller_id ||
        !controller->ops->get_stats) {
        return -1;
    }
    return controller->ops->get_stats(controller, out_stats);
}

static int backend_set_loopback(uint8_t controller_id,
                                bool enabled,
                                void *context) {
    can_controller_t *controller = (can_controller_t *)context;
    if (!controller || controller_id != controller->controller_id) {
        return -1;
    }
    return can_controller_set_loopback(controller, enabled);
}

static can_ipc_response_t request(const can_ipc_caller_t *caller,
                                  can_ipc_request_t *req) {
    can_ipc_response_t response;
    memset(&response, 0, sizeof(response));
    assert(can_service_handle_request(caller, req, &response) == response.status);
    return response;
}

static uint32_t register_client(uint64_t owner_id, uint32_t rights) {
    can_ipc_caller_t caller = {.caller_id = owner_id, .rights = rights};
    can_ipc_request_t req;
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_REGISTER_CLIENT;
    can_ipc_response_t response = request(&caller, &req);
    assert(response.status == 0);
    assert(response.register_res.client_id != 0U);
    return response.register_res.client_id;
}

static void subscribe(const can_ipc_caller_t *caller,
                      uint32_t client_id,
                      uint32_t id,
                      uint32_t mask) {
    can_ipc_request_t req;
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_SUBSCRIBE_FILTER;
    req.client_id = client_id;
    req.subscribe.filter.id = id;
    req.subscribe.filter.mask = mask;
    assert(request(caller, &req).status == 0);
}

static can_frame_t make_classic_frame(uint32_t id,
                                      uint8_t controller_id,
                                      const uint8_t data[8],
                                      uint64_t timestamp_ns) {
    can_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.id = id;
    frame.dlc = 8U;
    frame.data_len = 8U;
    frame.controller_id = controller_id;
    frame.timestamp_ns = timestamp_ns;
    frame.kind = CAN_FRAME_DATA;
    memcpy(frame.data, data, 8U);
    return frame;
}

static int transmit_frame(const can_ipc_caller_t *caller,
                          uint32_t client_id,
                          const can_frame_t *frame) {
    can_ipc_request_t req;
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_TRANSMIT_FRAME;
    req.client_id = client_id;
    req.transmit.frame = *frame;
    req.transmit.priority = CAN_TX_PRIORITY_BEST_EFFORT;
    return request(caller, &req).status;
}

static bh_status_t isotp_transmit(const can_frame_t *frame, void *context) {
    isotp_client_t *client = (isotp_client_t *)context;
    can_frame_t routed = *frame;
    routed.controller_id = 0U;
    return transmit_frame(&client->caller, client->client_id, &routed) == 0
        ? BH_OK : BH_ERR_TRY_AGAIN;
}

static bh_status_t accept_isotp_frame(const can_frame_t *frame, void *context) {
    return frame != NULL && context == NULL ? BH_OK : BH_ERR_INVALID_ARGUMENT;
}

static bh_status_t uds_read_serial(uint16_t did,
                                   void *context,
                                   uint8_t *output,
                                   uint16_t capacity,
                                   uint16_t *length) {
    static const uint8_t serial[] = "BMS-SIM-0001";
    (void)did;
    (void)context;
    if (!output || !length || capacity < sizeof(serial) - 1U) {
        return BH_ERR_OVERFLOW;
    }
    memcpy(output, serial, sizeof(serial) - 1U);
    *length = (uint16_t)(sizeof(serial) - 1U);
    return BH_OK;
}

static int feed_client_queue(const can_ipc_caller_t *caller,
                             uint32_t client_id,
                             bh_isotp_session_t *session,
                             uint64_t now_us) {
    can_frame_t frame;
    int fed = 0;
    int result;
    while ((result = can_service_receive(caller, client_id, &frame)) == 1) {
        bh_status_t status = bh_isotp_rx_feed(session, &frame, now_us);
        if (status != BH_OK) {
            return -1;
        }
        fed++;
    }
    return result < 0 ? -1 : fed;
}

static int diagnostic_pump(diagnostic_demo_t *demo, uint64_t now_us) {
    if (can_service_poll_backend() < 0) {
        return -1;
    }
    if (feed_client_queue(&demo->ecu_tx.caller, demo->ecu_tx.client_id,
                          &demo->ecu_isotp, now_us) < 0 ||
        feed_client_queue(&demo->client_tx.caller, demo->client_tx.client_id,
                          &demo->client_isotp, now_us) < 0) {
        return -1;
    }

    if (bh_isotp_rx_is_complete(&demo->ecu_isotp) && !demo->uds_dispatched) {
        demo->uds_status = bh_uds_dispatch(
            &demo->uds_context,
            bh_isotp_rx_buffer(&demo->ecu_isotp),
            bh_isotp_rx_length(&demo->ecu_isotp),
            demo->uds_response,
            sizeof(demo->uds_response),
            &demo->uds_response_length,
            &demo->uds_error);
        if (demo->uds_status != BH_OK ||
            demo->uds_error != BH_UDS_ERROR_NONE) {
            return -1;
        }
        demo->uds_dispatched = true;
        if (bh_isotp_tx_send(&demo->ecu_isotp,
                             demo->uds_response,
                             demo->uds_response_length,
                             now_us) != BH_OK) {
            return -1;
        }
    }
    if (bh_isotp_rx_poll(&demo->ecu_isotp, now_us) != BH_OK ||
        bh_isotp_rx_poll(&demo->client_isotp, now_us) != BH_OK) {
        return -1;
    }
    if (bh_isotp_tx_poll(&demo->ecu_isotp, now_us) != BH_OK ||
        bh_isotp_tx_poll(&demo->client_isotp, now_us) != BH_OK) {
        return -1;
    }
    return 0;
}

static can_ipc_caller_t authorized_caller(uint64_t owner_id, uint32_t rights) {
    can_ipc_caller_t caller = {.caller_id = owner_id, .rights = rights};
    return caller;
}

static uint64_t now_ns(void) {
    struct timespec ts;
    assert(timespec_get(&ts, TIME_UTC) == TIME_UTC);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int compare_u64(const void *left, const void *right) {
    uint64_t a = *(const uint64_t *)left;
    uint64_t b = *(const uint64_t *)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

static void run_demo_and_regressions(can_controller_t *controller) {
    const uint32_t rw_diag =
        CAN_RIGHT_SUBSCRIBE | CAN_RIGHT_TX | CAN_RIGHT_DIAG | CAN_RIGHT_LOOPBACK;
    const uint32_t rx_diag = CAN_RIGHT_SUBSCRIBE | CAN_RIGHT_DIAG;
    const uint32_t tx = CAN_RIGHT_TX;

    can_service_init();
    can_service_backend_ops_t backend = {
        .transmit = backend_transmit,
        .receive = backend_receive,
        .get_state = backend_get_state,
        .get_stats = backend_get_stats,
        .set_loopback = backend_set_loopback,
        .context = controller,
    };
    assert(can_service_bind_backend(&backend) == 0);

    can_ipc_caller_t battery = authorized_caller(0xB001U, tx | CAN_RIGHT_LOOPBACK);
    can_ipc_caller_t ecu = authorized_caller(0xE001U, rw_diag);
    can_ipc_caller_t diagnostic = authorized_caller(0xD001U, rw_diag);
    can_ipc_caller_t dashboard = authorized_caller(0xA001U, rx_diag);
    can_ipc_caller_t slow_monitor = authorized_caller(0xA002U, rx_diag);
    can_ipc_caller_t fast_monitor = authorized_caller(0xA003U, rx_diag);

    uint32_t battery_id = register_client(battery.caller_id, battery.rights);
    uint32_t ecu_id = register_client(ecu.caller_id, ecu.rights);
    uint32_t diagnostic_id = register_client(diagnostic.caller_id,
                                             diagnostic.rights);
    uint32_t dashboard_id = register_client(dashboard.caller_id,
                                            dashboard.rights);
    uint32_t slow_id = register_client(slow_monitor.caller_id,
                                       slow_monitor.rights);
    uint32_t fast_id = register_client(fast_monitor.caller_id,
                                       fast_monitor.rights);

    can_ipc_request_t loopback_req;
    memset(&loopback_req, 0, sizeof(loopback_req));
    loopback_req.op = CAN_IPC_OP_SET_LOOPBACK;
    loopback_req.client_id = ecu_id;
    loopback_req.loopback.controller_id = 0U;
    loopback_req.loopback.enable = true;
    assert(request(&ecu, &loopback_req).status == 0);

    subscribe(&ecu, ecu_id, 0x7E0U, 0x7FFU);
    subscribe(&diagnostic, diagnostic_id, 0x7E8U, 0x7FFU);
    subscribe(&dashboard, dashboard_id, 384U, 0x7FFU);
    subscribe(&dashboard, dashboard_id, 384U, 0x700U);
    subscribe(&dashboard, dashboard_id, 385U, 0x7FFU);
    subscribe(&slow_monitor, slow_id, 384U, 0x7FFU);
    subscribe(&fast_monitor, fast_id, 384U, 0x7FFU);
    subscribe(&fast_monitor, fast_id, 385U, 0x7FFU);

    /* Battery ECU emits a real virtual CAN frame through the manager. */
    const uint8_t battery_payload[8] = {
        0xA0U, 0x0FU, 0x83U, 0xFFU, 0xC2U, 0x01U, 0U, 0U
    };
    can_frame_t battery_frame = make_classic_frame(
        384U, 0U, battery_payload, 1000000U);
    can_ipc_request_t invalid_priority;
    memset(&invalid_priority, 0, sizeof(invalid_priority));
    invalid_priority.op = CAN_IPC_OP_TRANSMIT_FRAME;
    invalid_priority.client_id = battery_id;
    invalid_priority.transmit.frame = battery_frame;
    invalid_priority.transmit.priority = (can_tx_priority_t)-1;
    assert(request(&battery, &invalid_priority).status == -1);
    invalid_priority.transmit.priority = CAN_TX_PRIORITY_BEST_EFFORT;
    invalid_priority.transmit.frame.data_len = 9U;
    invalid_priority.transmit.frame.dlc = 9U;
    assert(request(&battery, &invalid_priority).status == -1);
    assert(transmit_frame(&battery, battery_id, &battery_frame) == 0);
    assert(can_service_poll_backend() == 1);
    assert(can_subs_receive_depth(dashboard.caller_id, dashboard_id) == 1U);
    assert(can_service_receive(&dashboard, dashboard_id, &battery_frame) == 1);
    assert(can_service_receive(&slow_monitor, slow_id, &battery_frame) == 1);
    assert(can_service_receive(&fast_monitor, fast_id, &battery_frame) == 1);

    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t signal_store;
    bh_vehicle_signal_sample_t samples[BH_VEHICLE_GENERATED_SIGNAL_COUNT];
    assert(bh_vehicle_signal_catalogue_init(
               &catalogue,
               bh_vehicle_signal_generated_definitions,
               bh_vehicle_signal_generated_definition_count) == BH_OK);
    assert(bh_vehicle_signal_store_init(
               &signal_store, &catalogue, samples,
               BH_VEHICLE_GENERATED_SIGNAL_COUNT) == BH_OK);
    assert(bh_vehicle_signal_decode_frame(&catalogue, &signal_store,
                                          &battery_frame, 1000U) == BH_OK);
    const bh_vehicle_signal_sample_t *voltage = NULL;
    assert(bh_vehicle_signal_store_get(
               &catalogue, &signal_store,
               BH_VEHICLE_SIGNAL_ID_BATTERYMEASUREMENTS_VOLTAGE,
               1000U, &voltage) == BH_OK);
    assert(voltage && voltage->value_numerator == 4000);
    assert(voltage->value_denominator == 10U);

    /* UDS ReadDataByIdentifier response is longer than one CAN frame. */
    diagnostic_demo_t demo;
    memset(&demo, 0, sizeof(demo));
    demo.controller = controller;
    demo.ecu_tx = (isotp_client_t){.caller = ecu, .client_id = ecu_id};
    demo.client_tx = (isotp_client_t){.caller = diagnostic,
                                      .client_id = diagnostic_id};
    assert(bh_uds_did_registry_init(&demo.did_registry,
                                    demo.did_entries, 1U) == BH_OK);
    assert(bh_uds_dtc_registry_init(&demo.dtc_registry,
                                    demo.dtc_entries, 1U) == BH_OK);
    assert(bh_uds_context_init(&demo.uds_context,
                               &demo.did_registry,
                               &demo.dtc_registry) == BH_OK);
    bh_uds_did_t serial_did = {
        .did = 0xF190U,
        .max_response_length = 12U,
        .read = uds_read_serial,
    };
    assert(bh_uds_did_registry_register(&demo.did_registry,
                                        &serial_did) == BH_OK);
    bh_isotp_config_t ecu_config = {
        .tx_can_id = 0x7E8U,
        .rx_can_id = 0x7E0U,
        .rx_timeout_us = 1000000U,
        .tx_timeout_us = 1000000U,
        .max_wait_frames = 4U,
        .max_message_length = 64U,
        .transmit = isotp_transmit,
        .transmit_context = &demo.ecu_tx,
    };
    bh_isotp_config_t diagnostic_config = ecu_config;
    diagnostic_config.tx_can_id = 0x7E0U;
    diagnostic_config.rx_can_id = 0x7E8U;
    diagnostic_config.transmit_context = &demo.client_tx;
    assert(bh_isotp_init(&demo.ecu_isotp, &ecu_config,
                         demo.ecu_rx_buffer, sizeof(demo.ecu_rx_buffer)) == BH_OK);
    assert(bh_isotp_init(&demo.client_isotp, &diagnostic_config,
                         demo.client_rx_buffer,
                         sizeof(demo.client_rx_buffer)) == BH_OK);

    static const uint8_t uds_request[] = {0x22U, 0xF1U, 0x90U};
    assert(bh_isotp_tx_send(&demo.client_isotp, uds_request,
                            sizeof(uds_request), 2000U) == BH_OK);
    for (uint64_t tick = 0U; tick < 16U &&
         !bh_isotp_rx_is_complete(&demo.client_isotp); ++tick) {
        assert(diagnostic_pump(&demo, 2000U + tick * 100U) == 0);
    }
    assert(demo.uds_dispatched);
    assert(demo.uds_response_length == 15U);
    assert(bh_isotp_rx_is_complete(&demo.client_isotp));
    assert(bh_isotp_rx_length(&demo.client_isotp) == 15U);
    const uint8_t *uds_response =
        bh_isotp_rx_buffer(&demo.client_isotp);
    assert(uds_response[0] == 0x62U &&
           uds_response[1] == 0xF1U &&
           uds_response[2] == 0x90U &&
           memcmp(&uds_response[3], "BMS-SIM-0001", 12U) == 0);

    /* A missing consecutive frame times out; malformed lengths fail closed. */
    uint8_t timeout_rx_buffer[32];
    bh_isotp_session_t timeout_session;
    bh_isotp_config_t timeout_config = diagnostic_config;
    timeout_config.rx_timeout_us = 1000U;
    timeout_config.transmit = accept_isotp_frame;
    timeout_config.transmit_context = NULL;
    assert(bh_isotp_init(&timeout_session, &timeout_config,
                         timeout_rx_buffer, sizeof(timeout_rx_buffer)) == BH_OK);
    can_frame_t missing_cf = make_classic_frame(
        0x7E8U, 0U, (const uint8_t[8]){0x10U, 10U, 1U, 2U, 3U, 4U, 5U, 6U},
        0U);
    assert(bh_isotp_rx_feed(&timeout_session, &missing_cf, 4000U) == BH_OK);
    assert(bh_isotp_rx_poll(&timeout_session, 5001U) == BH_ERR_TIMEOUT);
    assert(bh_isotp_last_error(&timeout_session) == BH_ISOTP_ERROR_TIMEOUT);
    bh_isotp_reset(&timeout_session);
    missing_cf.data[1] = 7U;
    assert(bh_isotp_rx_feed(&timeout_session, &missing_cf, 6000U) ==
           BH_ERR_INVALID_ARGUMENT);
    assert(bh_isotp_last_error(&timeout_session) == BH_ISOTP_ERROR_LENGTH);

    /* A full slow queue drops only its own copies; later clients still receive. */
    uint32_t max_depth = 0U;
    for (uint32_t i = 0U; i < CAN_SVC_RX_QUEUE_DEPTH; ++i) {
        assert(transmit_frame(&battery, battery_id, &battery_frame) == 0);
        assert(can_service_poll_backend() == 1);
        assert(can_service_receive(&dashboard, dashboard_id, &battery_frame) == 1);
        assert(battery_frame.id == 384U);
        assert(can_service_receive(&fast_monitor, fast_id, &battery_frame) == 1);
        assert(battery_frame.id == 384U);
        uint32_t depth =
            can_subs_receive_depth(slow_monitor.caller_id, slow_id);
        if (depth > max_depth) {
            max_depth = depth;
        }
    }
    for (uint32_t i = 0U; i < 2U; ++i) {
        assert(transmit_frame(&battery, battery_id, &battery_frame) == 0);
        assert(can_service_poll_backend() == 1);
    }
    assert(can_subs_receive_depth(slow_monitor.caller_id, slow_id) ==
           CAN_SVC_RX_QUEUE_DEPTH);
    assert(can_subs_receive_drops(slow_monitor.caller_id, slow_id) == 2U);
    assert(can_subs_receive_depth(dashboard.caller_id, dashboard_id) == 2U);
    assert(can_subs_receive_drops(dashboard.caller_id, dashboard_id) == 0U);
    assert(can_subs_receive_depth(fast_monitor.caller_id, fast_id) == 2U);
    assert(can_subs_receive_drops(fast_monitor.caller_id, fast_id) == 0U);
    for (uint32_t i = 0U; i < CAN_SVC_RX_QUEUE_DEPTH; ++i) {
        assert(can_service_receive(&slow_monitor, slow_id, &battery_frame) == 1);
        assert(battery_frame.id == 384U);
    }
    for (uint32_t i = 0U; i < 2U; ++i) {
        assert(can_service_receive(&dashboard, dashboard_id, &battery_frame) == 1);
        assert(battery_frame.id == 384U);
        assert(can_service_receive(&fast_monitor, fast_id, &battery_frame) == 1);
        assert(battery_frame.id == 384U);
    }
    uint64_t slow_monitor_drops =
        can_subs_receive_drops(slow_monitor.caller_id, slow_id);

    const uint8_t vehicle_payload[8] = {75U, 98U, 176U, 0U, 5U, 0U, 0U, 0U};
    can_frame_t vehicle_frame = make_classic_frame(
        385U, 0U, vehicle_payload, 3000000U);
    assert(transmit_frame(&battery, battery_id, &vehicle_frame) == 0);
    assert(can_service_poll_backend() == 1);
    assert(can_service_receive(&fast_monitor, fast_id, &vehicle_frame) == 1);
    assert(can_service_receive(&dashboard, dashboard_id, &vehicle_frame) == 1);
    assert(can_service_receive(&slow_monitor, slow_id, &vehicle_frame) == 0);

    /* Owner binding, stale IDs and explicit release prevent cross-client reads. */
    can_ipc_caller_t forged = authorized_caller(0xBADU, rx_diag);
    assert(can_service_receive(&forged, dashboard_id, &vehicle_frame) == -1);
    uint32_t stale_id = slow_id;
    assert(can_service_release_client(&slow_monitor, slow_id) == 0);
    assert(can_service_receive(&slow_monitor, stale_id, &vehicle_frame) == -1);
    uint32_t reused_id = register_client(slow_monitor.caller_id,
                                         slow_monitor.rights);
    assert(reused_id != stale_id);
    assert(can_service_receive(&slow_monitor, stale_id, &vehicle_frame) == -1);

    /* Exercise wraparound and measure the host-only service receive path. */
    uint64_t latencies[101];
    for (uint32_t i = 0U; i < 101U; ++i) {
        uint64_t begin = now_ns();
        battery_frame.timestamp_ns = begin;
        assert(transmit_frame(&battery, battery_id, &battery_frame) == 0);
        assert(can_service_poll_backend() == 1);
        if (can_subs_receive_depth(dashboard.caller_id, dashboard_id) > max_depth) {
            max_depth = can_subs_receive_depth(dashboard.caller_id, dashboard_id);
        }
        assert(can_service_receive(&dashboard, dashboard_id, &battery_frame) == 1);
        uint64_t end = now_ns();
        latencies[i] = end >= begin ? end - begin : 0U;
    }
    qsort(latencies, 101U, sizeof(latencies[0]), compare_u64);

    const size_t per_client_queue_bytes =
        CAN_SVC_RX_QUEUE_DEPTH * sizeof(can_frame_t);
    printf("CAN_PIPELINE_METRICS frame=%zuB rx_queue=%zuB/client depth=%u "
           "max_depth=%u slow_client_drops=%llu "
           "latency_ns[p50=%llu,p95=%llu,p99=%llu]\n",
           sizeof(can_frame_t), per_client_queue_bytes,
           CAN_SVC_RX_QUEUE_DEPTH, max_depth,
           (unsigned long long)slow_monitor_drops,
           (unsigned long long)latencies[50],
           (unsigned long long)latencies[95],
           (unsigned long long)latencies[99]);

    const bh_vehicle_signal_sample_t *stale_voltage = NULL;
    assert(bh_vehicle_signal_store_get(
               &catalogue, &signal_store,
               BH_VEHICLE_SIGNAL_ID_BATTERYMEASUREMENTS_VOLTAGE,
               102000U, &stale_voltage) == BH_ERR_TRY_AGAIN);
    assert(stale_voltage &&
           stale_voltage->validity == BH_VEHICLE_SIGNAL_STALE);

    can_ipc_request_t stats_req;
    memset(&stats_req, 0, sizeof(stats_req));
    stats_req.op = CAN_IPC_OP_QUERY_STATS;
    stats_req.client_id = dashboard_id;
    stats_req.query.controller_id = 0U;
    can_ipc_response_t stats = request(&dashboard, &stats_req);
    assert(stats.status == 0);
    assert(stats.stats.stats.tx_frames > 0U);
    assert(stats.stats.stats.tx_drops >= 2U);
    assert(stats.stats.stats.rx_frames > 0U);
    assert(stats.stats.stats.rx_drops >= 2U);

    /* Backend backpressure, stop/restart, bus-off recovery and stale queues. */
    memset(&loopback_req, 0, sizeof(loopback_req));
    loopback_req.op = CAN_IPC_OP_SET_LOOPBACK;
    loopback_req.client_id = ecu_id;
    loopback_req.loopback.controller_id = 0U;
    loopback_req.loopback.enable = false;
    assert(request(&ecu, &loopback_req).status == 0);
    assert(transmit_frame(&battery, battery_id, &battery_frame) == -1);
    loopback_req.loopback.enable = true;
    assert(request(&ecu, &loopback_req).status == 0);
    assert(transmit_frame(&battery, battery_id, &battery_frame) == 0);
    assert(virt_can_rx_depth(controller) == 1U);
    assert(virt_can_force_bus_off(controller) == 0);
    assert(virt_can_rx_depth(controller) == 0U);
    can_controller_state_t state;
    assert(controller->ops->get_state(controller, &state) == 0);
    assert(state == CAN_CTRL_BUS_OFF);
    assert(controller->ops->recover_bus(controller) == 0);
    assert(controller->ops->get_state(controller, &state) == 0);
    assert(state == CAN_CTRL_ERROR_ACTIVE);
    assert(controller->stats.bus_off_count == 1U);
    assert(controller->stats.recoveries == 1U);

    /* A service restart invalidates all prior client handles. */
    can_service_init();
    assert(!can_subs_client_valid(dashboard_id));
    uint32_t after_restart = register_client(dashboard.caller_id,
                                             dashboard.rights);
    assert(after_restart != dashboard_id);
}

int main(void) {
    assert(virt_can_register() == 0);
    can_controller_t *controller = virt_can_get_controller();
    assert(controller != NULL);
    assert(controller->ops->start(controller) == 0);

    run_demo_and_regressions(controller);
    assert(virt_can_unregister() == 0);
    puts("CAN_VIRTUAL_ECU_DEMO: PASS (host simulation; not native IPC or hardware)");
    return 0;
}
