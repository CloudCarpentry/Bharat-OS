#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "can_service.h"

static int g_fwd_count = 0;
static uint8_t g_last_dst = 0xFFu;
static uint32_t g_last_id = 0u;

static int record_tx(const can_frame_t *frame, can_tx_priority_t priority, void *ctx) {
    (void)priority;
    (void)ctx;
    g_fwd_count++;
    g_last_dst = frame->controller_id;
    g_last_id = frame->id;
    return 0;
}

static void test_gateway_forwarding(void) {
    can_gateway_reset();

    can_filter_t filter;
    memset(&filter, 0, sizeof(filter));
    filter.id = 0x120u;
    filter.mask = 0x7F0u;

    /* Reject invalid inputs and self-loop rules (echo storm prevention) */
    assert(can_gateway_install_rule(0u, 1u, NULL) == -1);
    assert(can_gateway_install_rule(CAN_CTRL_MAX_CONTROLLERS, 1u, &filter) == -1);
    assert(can_gateway_install_rule(0u, CAN_CTRL_MAX_CONTROLLERS, &filter) == -1);
    assert(can_gateway_install_rule(0u, 0u, &filter) == -1);

    /* Install valid directional rule: ctrl 0 -> ctrl 1 */
    assert(can_gateway_install_rule(0u, 1u, &filter) == 0);

    can_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.controller_id = 0u;
    frame.id = 0x125u;
    frame.data_len = 8u;
    frame.dlc = 8u;
    frame.kind = CAN_FRAME_DATA;

    /* Reject malformed classic CAN frame and NULL tx callback */
    assert(can_gateway_forward(&frame, NULL, NULL) == -1);
    frame.data_len = 12u;
    assert(can_gateway_forward(&frame, record_tx, NULL) == -1);
    frame.data_len = 8u;

    /* Matching frame on src controller forwards once to dst controller */
    g_fwd_count = 0;
    g_last_dst = 0xFFu;
    g_last_id = 0u;
    assert(can_gateway_forward(&frame, record_tx, NULL) == 1);
    assert(g_fwd_count == 1 && g_last_dst == 1u && g_last_id == 0x125u);

    /* Re-injecting the forwarded frame on dst controller does not loop back */
    can_frame_t echoed = frame;
    echoed.controller_id = g_last_dst;
    g_fwd_count = 0;
    assert(can_gateway_forward(&echoed, record_tx, NULL) == 0);
    assert(g_fwd_count == 0);

    /* Non-matching ID on src controller is ignored */
    can_frame_t other = frame;
    other.id = 0x300u;
    assert(can_gateway_forward(&other, record_tx, NULL) == 0);
    assert(g_fwd_count == 0);

    /* Rule table capacity limit is enforced */
    can_gateway_reset();
    for (int i = 0; i < CAN_GW_MAX_RULES; i++) {
        assert(can_gateway_install_rule(0u, 1u, &filter) == 0);
    }
    assert(can_gateway_install_rule(0u, 1u, &filter) == -1);
}

int main(void) {
    test_gateway_forwarding();
    printf("test_can_gateway passed.\n");
    return 0;
}
