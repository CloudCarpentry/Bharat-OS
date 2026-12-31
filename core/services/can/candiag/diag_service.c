#include "../can_service.h"
#include <lib/base/string.h>
#include <stddef.h>

static can_controller_state_t g_states[CAN_CTRL_MAX_CONTROLLERS];
static can_controller_stats_t g_stats[CAN_CTRL_MAX_CONTROLLERS];

void can_diag_reset(void) {
    memset(g_states, 0, sizeof(g_states));
    memset(g_stats, 0, sizeof(g_stats));
}

int can_diag_set_state(uint8_t controller_id, can_controller_state_t state) {
    if (controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    g_states[controller_id] = state;
    if (state == CAN_CTRL_BUS_OFF) {
        g_stats[controller_id].bus_off_count++;
    } else if (state == CAN_CTRL_ERROR_PASSIVE) {
        g_stats[controller_id].error_passive_count++;
    } else if (state == CAN_CTRL_RECOVERING) {
        g_stats[controller_id].recoveries++;
    }
    return 0;
}

int can_diag_get_state(uint8_t controller_id, can_controller_state_t *out_state) {
    if (!out_state || controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    *out_state = g_states[controller_id];
    return 0;
}

int can_diag_record_tx(uint8_t controller_id) {
    if (controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    g_stats[controller_id].tx_frames++;
    return 0;
}

int can_diag_record_rx(uint8_t controller_id) {
    if (controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    g_stats[controller_id].rx_frames++;
    return 0;
}

int can_diag_record_drop(uint8_t controller_id) {
    if (controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    g_stats[controller_id].rx_drops++;
    return 0;
}

int can_diag_get_stats(uint8_t controller_id, can_controller_stats_t *out_stats) {
    if (!out_stats || controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    *out_stats = g_stats[controller_id];
    return 0;
}
