#include "drivers/can/virt_can.h"
#include <lib/base/string.h>

typedef struct {
    can_frame_t rx_queue[VIRT_CAN_RX_QUEUE_DEPTH];
    uint16_t head;
    uint16_t tail;
    uint16_t count;
} virt_can_priv_t;

static virt_can_priv_t g_virt_can_priv;
static can_controller_t g_virt_can_ctrl;

static void virt_can_clear_rx(virt_can_priv_t *priv) {
    if (g_virt_can_ctrl.stats.rx_drops <= UINT64_MAX - priv->count) {
        g_virt_can_ctrl.stats.rx_drops += priv->count;
    } else {
        g_virt_can_ctrl.stats.rx_drops = UINT64_MAX;
    }
    memset(priv->rx_queue, 0, sizeof(priv->rx_queue));
    priv->head = 0U;
    priv->tail = 0U;
    priv->count = 0U;
}

static int virt_can_start(can_controller_t *ctrl) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv ||
        ctrl->state != CAN_CTRL_STOPPED) {
        return -1;
    }
    return can_controller_set_state(ctrl, CAN_CTRL_ERROR_ACTIVE);
}

static int virt_can_stop(can_controller_t *ctrl) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv) {
        return -1;
    }
    virt_can_clear_rx((virt_can_priv_t *)ctrl->priv);
    return can_controller_set_state(ctrl, CAN_CTRL_STOPPED);
}

static int virt_can_transmit(can_controller_t *ctrl, const can_frame_t *frame) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv || !frame ||
        frame->controller_id != ctrl->controller_id ||
        can_controller_validate_frame(frame, ctrl->caps.can_fd) != 0 ||
        (ctrl->state != CAN_CTRL_ERROR_ACTIVE &&
         ctrl->state != CAN_CTRL_ERROR_PASSIVE) ||
        ctrl->listen_only_enabled || !ctrl->loopback_enabled) {
        return -1;
    }

    virt_can_priv_t *priv = (virt_can_priv_t *)ctrl->priv;
    if (priv->count >= VIRT_CAN_RX_QUEUE_DEPTH) {
        return -1;
    }
    priv->rx_queue[priv->tail] = *frame;
    priv->tail = (uint16_t)((priv->tail + 1U) % VIRT_CAN_RX_QUEUE_DEPTH);
    priv->count++;
    return 0;
}

static int virt_can_receive(can_controller_t *ctrl, can_frame_t *out_frame) {
    return virt_can_poll_rx(ctrl, out_frame);
}

static int virt_can_set_filters(can_controller_t *ctrl,
                                const can_filter_t *filters,
                                size_t count) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv ||
        (!filters && count != 0U) || count > CAN_CTRL_MAX_FILTERS) {
        return -1;
    }
    for (size_t i = 0U; i < count; ++i) {
        uint32_t maximum_id = filters[i].match_extended
            ? 0x1FFFFFFFU : 0x7FFU;
        if ((filters[i].extended_only && !filters[i].match_extended) ||
            filters[i].id > maximum_id || filters[i].mask > maximum_id) {
            return -1;
        }
    }
    return 0;
}

static int virt_can_set_loopback(can_controller_t *ctrl, bool enabled) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv || !ctrl->caps.loopback) {
        return -1;
    }
    ctrl->loopback_enabled = enabled;
    return 0;
}

static int virt_can_set_listen_only(can_controller_t *ctrl, bool enabled) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv || !ctrl->caps.listen_only) {
        return -1;
    }
    ctrl->listen_only_enabled = enabled;
    return 0;
}

static int virt_can_get_state(can_controller_t *ctrl,
                              can_controller_state_t *out_state) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv || !out_state) {
        return -1;
    }
    *out_state = ctrl->state;
    return 0;
}

static int virt_can_get_stats(can_controller_t *ctrl,
                              can_controller_stats_t *out_stats) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv || !out_stats) {
        return -1;
    }
    *out_stats = ctrl->stats;
    return 0;
}

static int virt_can_recover_bus(can_controller_t *ctrl) {
    if (!ctrl || ctrl->priv != &g_virt_can_priv ||
        ctrl->state != CAN_CTRL_BUS_OFF) {
        return -1;
    }
    virt_can_clear_rx((virt_can_priv_t *)ctrl->priv);
    if (can_controller_set_state(ctrl, CAN_CTRL_RECOVERING) != 0 ||
        can_controller_set_state(ctrl, CAN_CTRL_ERROR_ACTIVE) != 0) {
        return -1;
    }
    ctrl->stats.recoveries++;
    return 0;
}

static const can_controller_ops_t g_virt_can_ops = {
    .start = virt_can_start,
    .stop = virt_can_stop,
    .transmit = virt_can_transmit,
    .receive = virt_can_receive,
    .set_filters = virt_can_set_filters,
    .set_loopback = virt_can_set_loopback,
    .set_listen_only = virt_can_set_listen_only,
    .get_state = virt_can_get_state,
    .get_stats = virt_can_get_stats,
    .recover_bus = virt_can_recover_bus,
};

int virt_can_register(void) {
    can_controller_t *registered = can_controller_core_get(0U);
    if (registered == &g_virt_can_ctrl) {
        return 0;
    }
    if (registered != NULL) {
        return -1;
    }

    memset(&g_virt_can_ctrl, 0, sizeof(g_virt_can_ctrl));
    memset(&g_virt_can_priv, 0, sizeof(g_virt_can_priv));
    g_virt_can_ctrl.name = "virt_can0";
    g_virt_can_ctrl.controller_id = 0U;
    g_virt_can_ctrl.ops = &g_virt_can_ops;
    g_virt_can_ctrl.priv = &g_virt_can_priv;
    g_virt_can_ctrl.caps.classical_can = true;
    g_virt_can_ctrl.caps.can_fd = true;
    g_virt_can_ctrl.caps.loopback = true;
    g_virt_can_ctrl.caps.listen_only = true;
    g_virt_can_ctrl.caps.min_bitrate = 10000U;
    g_virt_can_ctrl.caps.max_bitrate = 1000000U;
    g_virt_can_ctrl.caps.min_data_bitrate = 10000U;
    g_virt_can_ctrl.caps.max_data_bitrate = 2000000U;

    return can_controller_core_register(&g_virt_can_ctrl);
}

int virt_can_unregister(void) {
    if (can_controller_core_get(0U) != &g_virt_can_ctrl) {
        return -1;
    }
    if (g_virt_can_ctrl.state != CAN_CTRL_STOPPED &&
        virt_can_stop(&g_virt_can_ctrl) != 0) {
        return -1;
    }
    return can_controller_core_unregister(&g_virt_can_ctrl);
}

can_controller_t *virt_can_get_controller(void) {
    return can_controller_core_get(0U) == &g_virt_can_ctrl
        ? &g_virt_can_ctrl : NULL;
}

int virt_can_poll_rx(can_controller_t *ctrl, can_frame_t *out_frame) {
    if (!ctrl || ctrl != &g_virt_can_ctrl ||
        ctrl->priv != &g_virt_can_priv || !out_frame ||
        ctrl->state == CAN_CTRL_STOPPED) {
        return -1;
    }
    virt_can_priv_t *priv = (virt_can_priv_t *)ctrl->priv;
    if (priv->count == 0U) {
        return -1;
    }
    *out_frame = priv->rx_queue[priv->head];
    memset(&priv->rx_queue[priv->head], 0, sizeof(priv->rx_queue[priv->head]));
    priv->head = (uint16_t)((priv->head + 1U) % VIRT_CAN_RX_QUEUE_DEPTH);
    priv->count--;
    ctrl->stats.rx_frames++;
    return 0;
}

int virt_can_force_bus_off(can_controller_t *ctrl) {
    if (!ctrl || ctrl != &g_virt_can_ctrl ||
        ctrl->state == CAN_CTRL_STOPPED) {
        return -1;
    }
    virt_can_clear_rx((virt_can_priv_t *)ctrl->priv);
    return can_controller_report_error(ctrl, CAN_CTRL_BUS_OFF);
}

uint16_t virt_can_rx_depth(const can_controller_t *ctrl) {
    if (!ctrl || ctrl != &g_virt_can_ctrl ||
        ctrl->priv != &g_virt_can_priv) {
        return 0U;
    }
    return ((const virt_can_priv_t *)ctrl->priv)->count;
}
