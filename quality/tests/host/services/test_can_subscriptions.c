#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "can_service.h"

static int g_deliveries = 0;
static uint32_t g_last_client = 0u;
static uint32_t g_last_id = 0u;

static void record_delivery(uint32_t client_id, const can_frame_t *frame, void *ctx) {
    (void)ctx;
    g_deliveries++;
    g_last_client = client_id;
    g_last_id = frame->id;
}

static void test_mixed_subscriptions(void) {
    can_subs_reset();

    uint32_t c1 = 0u;
    uint32_t c2 = 0u;
    assert(can_subs_register_client(NULL) == -1);
    assert(can_subs_register_client(&c1) == 0);
    assert(can_subs_register_client(&c2) == 0);
    assert(c1 != 0u && c2 != 0u && c1 != c2);
    assert(can_subs_client_valid(0u) == false);
    assert(can_subs_client_valid(c1) == true);
    assert(can_subs_client_valid(c2) == true);
    assert(can_subs_client_valid(999u) == false);

    can_filter_t f1;
    memset(&f1, 0, sizeof(f1));
    f1.id = 0x100u;
    f1.mask = 0x7F0u;

    can_filter_t f2;
    memset(&f2, 0, sizeof(f2));
    f2.id = 0x200u;
    f2.mask = 0x7F0u;

    /* Invalid subscribe/unsubscribe arguments rejected */
    assert(can_subs_subscribe(c1, NULL) == -1);
    assert(can_subs_subscribe(999u, &f1) == -1);
    assert(can_subs_unsubscribe(c1, NULL) == -1);
    assert(can_subs_unsubscribe(c1, &f1) == -1);

    /* Mixed client subscriptions; duplicate subscribe is idempotent */
    assert(can_subs_subscribe(c1, &f1) == 0);
    assert(can_subs_subscribe(c1, &f1) == 0);
    assert(can_subs_subscribe(c2, &f2) == 0);

    can_frame_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.controller_id = 0u;
    frame.data_len = 8u;
    frame.dlc = 8u;
    frame.kind = CAN_FRAME_DATA;

    /* Match client 1 only (single delivery despite duplicate subscribe call) */
    frame.id = 0x105u;
    g_deliveries = 0;
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == 1);
    assert(g_deliveries == 1 && g_last_client == c1 && g_last_id == 0x105u);

    /* Match client 2 only */
    frame.id = 0x20Au;
    g_deliveries = 0;
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == 1);
    assert(g_deliveries == 1 && g_last_client == c2 && g_last_id == 0x20Au);

    /* Non-matching frame delivers to nobody */
    frame.id = 0x350u;
    g_deliveries = 0;
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == 0);
    assert(g_deliveries == 0);

    /* Malformed frames rejected */
    frame.id = 0x105u;
    frame.data_len = 12u;
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == -1);
    frame.data_len = 8u;
    frame.id = 0x800u; /* invalid 11-bit standard CAN ID */
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == -1);

    /* Unsubscribe stops delivery to client 1 while client 2 remains active */
    assert(can_subs_unsubscribe(c1, &f1) == 0);
    assert(can_subs_unsubscribe(c1, &f1) == -1);
    frame.id = 0x105u;
    g_deliveries = 0;
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == 0);
    frame.id = 0x20Au;
    assert(can_subs_dispatch_rx(&frame, record_delivery, NULL) == 1);
    assert(g_deliveries == 1 && g_last_client == c2);
}

int main(void) {
    test_mixed_subscriptions();
    printf("test_can_subscriptions passed.\n");
    return 0;
}
