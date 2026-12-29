#include "../can_service.h"
#include <lib/base/string.h>
#include <stddef.h>

typedef struct {
    bool in_use;
    uint8_t src_controller_id;
    uint8_t dst_controller_id;
    can_filter_t filter;
} can_gw_rule_t;

static can_gw_rule_t g_gw_rules[CAN_GW_MAX_RULES];

void can_gateway_reset(void) {
    memset(g_gw_rules, 0, sizeof(g_gw_rules));
}

int can_gateway_install_rule(uint8_t src_ctrl, uint8_t dst_ctrl, const can_filter_t *filter) {
    if (!filter) {
        return -1;
    }
    if (src_ctrl >= CAN_CTRL_MAX_CONTROLLERS || dst_ctrl >= CAN_CTRL_MAX_CONTROLLERS) {
        return -1;
    }
    /* Reject self-loop forwarding rules. */
    if (src_ctrl == dst_ctrl) {
        return -1;
    }
    for (int i = 0; i < CAN_GW_MAX_RULES; i++) {
        if (!g_gw_rules[i].in_use) {
            g_gw_rules[i].in_use = true;
            g_gw_rules[i].src_controller_id = src_ctrl;
            g_gw_rules[i].dst_controller_id = dst_ctrl;
            g_gw_rules[i].filter = *filter;
            return 0;
        }
    }
    return -1;
}

int can_gateway_forward(const can_frame_t *frame, can_hw_tx_fn_t tx_fn, void *ctx) {
    if (!can_service_validate_frame(frame) || !tx_fn) {
        return -1;
    }
    int forwarded = 0;
    for (int i = 0; i < CAN_GW_MAX_RULES; i++) {
        if (!g_gw_rules[i].in_use) {
            continue;
        }
        if (g_gw_rules[i].src_controller_id != frame->controller_id) {
            continue;
        }
        if (!can_filter_match(&g_gw_rules[i].filter, frame)) {
            continue;
        }
        can_frame_t out = *frame;
        out.controller_id = g_gw_rules[i].dst_controller_id;
        if (tx_fn(&out, CAN_TX_PRIORITY_REALTIME, ctx) == 0) {
            forwarded++;
        }
    }
    return forwarded;
}
