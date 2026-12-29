#ifndef BHARAT_AUTOMOTIVE_DEMO_MULTI_ECU_H
#define BHARAT_AUTOMOTIVE_DEMO_MULTI_ECU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/can_client/can_client.h"
#include "bharat/uapi/syscall/bh_syscall_status.h"
#include "bharat/vehicle/bh_vehicle_signals.h"
#include "stack/can/isotp.h"
#include "stack/can/uds.h"
#include "vehicle_signal_catalogue.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Read-only, simulated multi-ECU automotive demonstration components.
 * All telemetry values are synthetic and clearly labeled as simulated.
 * No physical actuator commands are generated.
 */

#define BH_EV_CAN_ID_BATTERY 0x180U
#define BH_EV_CAN_ID_MOTOR   0x280U
#define BH_EV_CAN_ID_THERMAL 0x380U
#define BH_EV_CAN_ID_UDS_REQ 0x7E0U
#define BH_EV_CAN_ID_UDS_RSP 0x7E8U

#define BH_EV_ECU_RX_RING_CAP     8U
#define BH_EV_MONITOR_RX_RING_CAP 32U
#define BH_EV_ISOTP_BUF_CAP       64U
#define BH_EV_DIAG_MAX_DIDS       4U
#define BH_EV_DIAG_MAX_DTCS       4U

typedef enum {
    BH_EV_HEALTH_OK = 0,
    BH_EV_HEALTH_DEGRADED_MISSING = 1,
    BH_EV_HEALTH_DEGRADED_STALE = 2,
    BH_EV_HEALTH_FAULT_MALFORMED = 3,
    BH_EV_HEALTH_FAULT_BUS_OFF = 4,
    BH_EV_HEALTH_FAULT_OVERFLOW = 5
} bh_ev_monitor_health_t;

typedef struct {
    bh_can_client_t client;
    bh_can_rx_slot_t rx_ring[BH_EV_ECU_RX_RING_CAP];
    /* Simulated telemetry state (read-only) */
    uint16_t pack_voltage_dv;     /* 0.1 V units (e.g., 3840 = 384.0 V) */
    int16_t pack_current_da;      /* 0.1 A units (signed) */
    uint8_t soc_pct;              /* 0..100 % */
    int16_t cell_temp_ddegc;      /* 0.1 degC units */
    uint8_t diag_status;
    bool online;
    bool inject_malformed;
    uint32_t tx_count;
    uint32_t restart_count;
} bh_ev_battery_ecu_t;

typedef struct {
    bh_can_client_t client;
    bh_can_rx_slot_t rx_ring[BH_EV_ECU_RX_RING_CAP];
    int16_t motor_speed_rpm;
    int16_t motor_temp_ddegc;     /* 0.1 degC units */
    uint8_t op_status;
    bool online;
    uint32_t tx_count;
    uint32_t restart_count;
} bh_ev_motor_ecu_t;

typedef struct {
    bh_can_client_t client;
    bh_can_rx_slot_t rx_ring[BH_EV_ECU_RX_RING_CAP];
    int16_t coolant_temp_ddegc;   /* 0.1 degC units */
    uint8_t monitor_status;
    uint8_t over_temp_diag_event;
    bool online;
    uint32_t tx_count;
    uint32_t restart_count;
} bh_ev_thermal_ecu_t;

typedef struct {
    bh_can_client_t client;
    bh_can_rx_slot_t rx_ring[BH_EV_ECU_RX_RING_CAP];
    bh_isotp_session_t isotp_responder;
    bh_isotp_session_t isotp_requester;
    uint8_t responder_rx_buf[BH_EV_ISOTP_BUF_CAP];
    uint8_t responder_tx_buf[BH_EV_ISOTP_BUF_CAP];
    uint8_t requester_rx_buf[BH_EV_ISOTP_BUF_CAP];
    bh_uds_did_t did_entries[BH_EV_DIAG_MAX_DIDS];
    bh_uds_dtc_t dtc_entries[BH_EV_DIAG_MAX_DTCS];
    bh_uds_did_registry_t did_registry;
    bh_uds_dtc_registry_t dtc_registry;
    bh_uds_context_t uds;
    uint8_t last_response[BH_EV_ISOTP_BUF_CAP];
    uint32_t last_response_len;
    uint8_t last_nrc;
    uint32_t requests_sent;
    uint32_t responses_ok;
    uint32_t negative_responses;
    uint32_t timeouts;
    bool online;
    uint32_t restart_count;
} bh_ev_diag_ecu_t;

typedef struct {
    bh_can_client_t client;
    bh_can_rx_slot_t rx_ring[BH_EV_MONITOR_RX_RING_CAP];
    bh_vehicle_signal_catalogue_t catalogue;
    bh_vehicle_signal_store_t store;
    bh_vehicle_signal_sample_t samples[BH_VEHICLE_GENERATED_SIGNAL_COUNT];
    uint64_t freshness_limit_us;
    uint64_t last_rx_battery_us;
    uint64_t last_rx_motor_us;
    uint64_t last_rx_thermal_us;
    bool battery_seen;
    bool motor_seen;
    bool thermal_seen;
    uint8_t last_battery_seq;
    bool have_battery_seq;
    uint32_t frames_received;
    uint32_t signals_decoded;
    uint32_t malformed_frames;
    uint32_t queue_overflows;
    uint32_t bus_off_events;
    uint32_t duplicate_or_ooo_frames;
    bh_ev_monitor_health_t health;
} bh_ev_central_monitor_t;

/* Battery ECU */
bh_status_t bh_ev_battery_ecu_init(bh_ev_battery_ecu_t *ecu,
                                   const bh_can_transport_ops_t *transport,
                                   void *transport_ctx,
                                   uint8_t controller_id);
bh_status_t bh_ev_battery_ecu_step(bh_ev_battery_ecu_t *ecu, uint32_t tick);
bh_status_t bh_ev_battery_ecu_restart(bh_ev_battery_ecu_t *ecu);

/* Motor ECU */
bh_status_t bh_ev_motor_ecu_init(bh_ev_motor_ecu_t *ecu,
                                 const bh_can_transport_ops_t *transport,
                                 void *transport_ctx,
                                 uint8_t controller_id);
bh_status_t bh_ev_motor_ecu_step(bh_ev_motor_ecu_t *ecu, uint32_t tick);
bh_status_t bh_ev_motor_ecu_restart(bh_ev_motor_ecu_t *ecu);

/* Thermal ECU */
bh_status_t bh_ev_thermal_ecu_init(bh_ev_thermal_ecu_t *ecu,
                                   const bh_can_transport_ops_t *transport,
                                   void *transport_ctx,
                                   uint8_t controller_id);
bh_status_t bh_ev_thermal_ecu_step(bh_ev_thermal_ecu_t *ecu, uint32_t tick);
bh_status_t bh_ev_thermal_ecu_restart(bh_ev_thermal_ecu_t *ecu);

/* Diagnostic ECU (ISO-TP + read-only UDS 0x22 / 0x19) */
bh_status_t bh_ev_diag_ecu_init(bh_ev_diag_ecu_t *ecu,
                                const bh_can_transport_ops_t *transport,
                                void *transport_ctx,
                                uint8_t controller_id,
                                const bh_ev_battery_ecu_t *battery,
                                const bh_ev_thermal_ecu_t *thermal);
bh_status_t bh_ev_diag_ecu_query_did(bh_ev_diag_ecu_t *ecu,
                                     uint16_t did,
                                     uint64_t now_us,
                                     uint32_t max_steps);
bh_status_t bh_ev_diag_ecu_query_dtcs(bh_ev_diag_ecu_t *ecu,
                                      uint8_t status_mask,
                                      uint64_t now_us,
                                      uint32_t max_steps);
bh_status_t bh_ev_diag_ecu_on_rx_frame(bh_ev_diag_ecu_t *ecu,
                                       const can_frame_t *frame,
                                       uint64_t now_us);
bh_status_t bh_ev_diag_ecu_poll(bh_ev_diag_ecu_t *ecu, uint64_t now_us);

/* Central Monitoring Application */
bh_status_t bh_ev_central_monitor_init(bh_ev_central_monitor_t *mon,
                                       const bh_can_transport_ops_t *transport,
                                       void *transport_ctx,
                                       uint8_t controller_id,
                                       uint64_t freshness_limit_us);
bh_status_t bh_ev_central_monitor_process_rx(bh_ev_central_monitor_t *mon,
                                             uint64_t now_us);
bh_ev_monitor_health_t bh_ev_central_monitor_evaluate_health(
    bh_ev_central_monitor_t *mon,
    uint64_t now_us);
size_t bh_ev_central_monitor_format_json(const bh_ev_central_monitor_t *mon,
                                         uint64_t now_us,
                                         char *out_buf,
                                         size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_AUTOMOTIVE_DEMO_MULTI_ECU_H */
