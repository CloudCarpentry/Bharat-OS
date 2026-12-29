#include <stdio.h>
#include <assert.h>
#include <stdbool.h>
#include "drivers/can/virt_can.h"

static can_frame_t make_frame(uint8_t sequence) {
    can_frame_t frame = {0};
    frame.controller_id = 0U;
    frame.id = 0x321U;
    frame.dlc = 8U;
    frame.data_len = 8U;
    frame.kind = CAN_FRAME_DATA;
    frame.data[0] = sequence;
    return frame;
}

void test_bus_off_recovery() {
    assert(virt_can_register() == 0);
    can_controller_t* ctrl = virt_can_get_controller();
    assert(ctrl != NULL);

    can_controller_t fake = {
        .ops = ctrl->ops,
        .state = CAN_CTRL_STOPPED,
    };
    assert(fake.ops->start(&fake) == -1);

    assert(ctrl->ops->start(ctrl) == 0);
    assert(ctrl->ops->set_loopback(ctrl, true) == 0);
    can_filter_t invalid_filter = {
        .id = 0x800U,
        .mask = 0x7FFU,
    };
    assert(ctrl->ops->set_filters(ctrl, &invalid_filter, 1U) == -1);
    assert(ctrl->ops->set_listen_only(ctrl, true) == 0);
    can_frame_t frame = make_frame(0U);
    assert(ctrl->ops->transmit(ctrl, &frame) == -1);
    assert(ctrl->ops->set_listen_only(ctrl, false) == 0);

    for (uint32_t i = 0U; i < VIRT_CAN_RX_QUEUE_DEPTH; ++i) {
        frame = make_frame((uint8_t)i);
        assert(ctrl->ops->transmit(ctrl, &frame) == 0);
    }
    assert(virt_can_rx_depth(ctrl) == VIRT_CAN_RX_QUEUE_DEPTH);
    frame = make_frame(0xFFU);
    assert(ctrl->ops->transmit(ctrl, &frame) == -1);

    can_frame_t received;
    for (uint32_t i = 0U; i < VIRT_CAN_RX_QUEUE_DEPTH / 2U; ++i) {
        assert(virt_can_poll_rx(ctrl, &received) == 0);
        assert(received.data[0] == (uint8_t)i);
    }
    for (uint32_t i = VIRT_CAN_RX_QUEUE_DEPTH;
         i < VIRT_CAN_RX_QUEUE_DEPTH + VIRT_CAN_RX_QUEUE_DEPTH / 2U; ++i) {
        frame = make_frame((uint8_t)i);
         assert(ctrl->ops->transmit(ctrl, &frame) == 0);
    }
    assert(virt_can_rx_depth(ctrl) == VIRT_CAN_RX_QUEUE_DEPTH);
    for (uint32_t i = VIRT_CAN_RX_QUEUE_DEPTH / 2U;
         i < VIRT_CAN_RX_QUEUE_DEPTH + VIRT_CAN_RX_QUEUE_DEPTH / 2U; ++i) {
        assert(virt_can_poll_rx(ctrl, &received) == 0);
        assert(received.data[0] == (uint8_t)i);
    }
    assert(virt_can_rx_depth(ctrl) == 0U);

    frame = make_frame(1U);
    assert(ctrl->ops->transmit(ctrl, &frame) == 0);
    uint64_t rx_drops_before_stop = ctrl->stats.rx_drops;
    assert(ctrl->ops->stop(ctrl) == 0);
    assert(virt_can_rx_depth(ctrl) == 0U);
    assert(ctrl->stats.rx_drops == rx_drops_before_stop + 1U);
    assert(ctrl->ops->start(ctrl) == 0);

    can_controller_state_t state;
    assert(ctrl->ops->get_state(ctrl, &state) == 0);
    assert(state == CAN_CTRL_ERROR_ACTIVE);

    assert(virt_can_force_bus_off(ctrl) == 0);
    assert(ctrl->ops->get_state(ctrl, &state) == 0);
    assert(state == CAN_CTRL_BUS_OFF);
    assert(virt_can_rx_depth(ctrl) == 0U);

    assert(ctrl->ops->recover_bus(ctrl) == 0);
    assert(ctrl->ops->get_state(ctrl, &state) == 0);
    assert(state == CAN_CTRL_ERROR_ACTIVE);

    can_controller_stats_t stats;
    assert(ctrl->ops->get_stats(ctrl, &stats) == 0);
    assert(stats.bus_off_count == 1);
    assert(stats.recoveries == 1U);

    assert(virt_can_unregister() == 0);
    assert(virt_can_get_controller() == NULL);
}

int main() {
    test_bus_off_recovery();
    printf("test_can_busoff_recovery passed.\n");
    return 0;
}
