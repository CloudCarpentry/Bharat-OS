#include "automotive_demo/multi_ecu.h"

#include <string.h>

static void put_u16_le(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8U) & 0xFFU);
}

static bh_status_t connect_and_register(bh_can_client_t *client, uint8_t controller_id) {
    bh_status_t st = bh_can_client_connect(client);
    if (st != BH_OK) {
        return st;
    }
    st = bh_can_client_register(client);
    if (st != BH_OK) {
        return st;
    }
    return bh_can_client_select_controller(client, controller_id);
}

bh_status_t bh_ev_thermal_ecu_init(bh_ev_thermal_ecu_t *ecu,
                                   const bh_can_transport_ops_t *transport,
                                   void *transport_ctx,
                                   uint8_t controller_id) {
    if (!ecu) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    memset(ecu, 0, sizeof(*ecu));
    bh_status_t st = bh_can_client_init(&ecu->client, transport, transport_ctx,
                                        ecu->rx_ring, BH_EV_ECU_RX_RING_CAP, 100U);
    if (st != BH_OK) {
        return st;
    }
    st = connect_and_register(&ecu->client, controller_id);
    if (st != BH_OK) {
        return st;
    }
    ecu->coolant_temp_ddegc = 420;  /* Simulated 42.0 degC */
    ecu->monitor_status = 0x01U;
    ecu->over_temp_diag_event = 0U;
    ecu->online = true;
    return BH_OK;
}

bh_status_t bh_ev_thermal_ecu_step(bh_ev_thermal_ecu_t *ecu, uint32_t tick) {
    if (!ecu) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    if (!ecu->online) {
        return BH_ERR_BAD_STATE;
    }

    int16_t coolant = (int16_t)(ecu->coolant_temp_ddegc + (int16_t)(tick % 4U));
    int16_t raw_temp = (int16_t)(coolant + 400);
    if (coolant >= 950) {
        ecu->over_temp_diag_event = 1U;
    }

    can_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.controller_id = ecu->client.controller_id;
    frame.id = BH_EV_CAN_ID_THERMAL;
    frame.kind = CAN_FRAME_DATA;
    frame.data_len = 8U;
    frame.dlc = 8U;
    put_u16_le(&frame.data[0], (uint16_t)raw_temp);
    frame.data[2] = ecu->monitor_status;
    frame.data[3] = ecu->over_temp_diag_event;

    bh_status_t st = bh_can_client_send(&ecu->client, &frame, BH_CAN_TX_PRIORITY_REALTIME, 50U);
    if (st == BH_OK) {
        ecu->tx_count++;
    }
    return st;
}

bh_status_t bh_ev_thermal_ecu_restart(bh_ev_thermal_ecu_t *ecu) {
    if (!ecu) {
        return BH_ERR_INVALID_ARGUMENT;
    }
    uint8_t ctrl = ecu->client.controller_id;
    bh_status_t st = BH_OK;
    if (!ecu->client.registered) {
        st = connect_and_register(&ecu->client, ctrl);
    } else {
        st = bh_can_client_select_controller(&ecu->client, ctrl);
    }
    if (st != BH_OK) {
        ecu->online = false;
        return st;
    }
    ecu->online = true;
    ecu->restart_count++;
    return BH_OK;
}
