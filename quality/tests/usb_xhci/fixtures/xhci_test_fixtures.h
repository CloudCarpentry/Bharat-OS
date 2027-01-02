// SPDX-License-Identifier: MIT
#ifndef BHARAT_USB_XHCI_TEST_FIXTURES_H
#define BHARAT_USB_XHCI_TEST_FIXTURES_H

#include "xhci_event.h"
#include "xhci_ring.h"
#include "xhci_sim.h"
#include "xhci_transaction.h"
#include "xhci_transfer.h"
#include "xhci_trb.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define XHCI_TEST_RING_TRBS 8u
#define XHCI_TEST_EVENT_SEGMENTS 2u
#define XHCI_TEST_EVENT_TRBS 16u
#define XHCI_TEST_TX_CAPACITY 16u

#define XHCI_TEST_CMD_DMA 0x00100000ull
#define XHCI_TEST_XFER_DMA 0x00200000ull
#define XHCI_TEST_EV_SEG0_DMA 0x00301000ull
#define XHCI_TEST_EV_SEG1_DMA 0x00311000ull
#define XHCI_TEST_BUFFER_DMA 0x00500000ull

typedef struct {
    bh_xhci_ring_t cmd_ring;
    bh_xhci_trb_t cmd_trbs[XHCI_TEST_RING_TRBS];
    uint8_t cmd_active[XHCI_TEST_RING_TRBS];

    bh_xhci_ring_t xfer_ring;
    bh_xhci_trb_t xfer_trbs[XHCI_TEST_RING_TRBS];
    uint8_t xfer_active[XHCI_TEST_RING_TRBS];

    bh_xhci_event_segment_t ev_segments[XHCI_TEST_EVENT_SEGMENTS];
    bh_xhci_trb_t ev_storage[XHCI_TEST_EVENT_SEGMENTS][XHCI_TEST_EVENT_TRBS];
    bh_xhci_event_ring_t ev_ring;

    bh_xhci_sim_t sim;

    bh_xhci_transaction_t tx_entries[XHCI_TEST_TX_CAPACITY];
    bh_xhci_tx_manager_t tx;
    bh_xhci_clock_ops_t clock;

    uint64_t now_ns;
    uint64_t timeout_ids[XHCI_TEST_TX_CAPACITY];
    uint32_t timeout_count;
} xhci_test_env_t;

uint64_t xhci_test_now_ns(void *ctx);
void xhci_test_on_timeout(void *ctx, uint64_t tx_id);

void xhci_test_env_init(xhci_test_env_t *env);

bh_xhci_status_t xhci_test_submit_cmd(xhci_test_env_t *env,
                                      const bh_xhci_trb_t *trb,
                                      uint16_t slot_id,
                                      uint64_t timeout_ns,
                                      uint64_t *out_tx_id,
                                      bh_xhci_td_t *out_td);

bh_xhci_status_t xhci_test_submit_xfer(xhci_test_env_t *env,
                                       uint8_t slot_id,
                                       uint8_t endpoint_id,
                                       const bh_xhci_trb_t *trb,
                                       uint32_t length,
                                       uint64_t timeout_ns,
                                       uint64_t *out_tx_id,
                                       bh_xhci_td_t *out_td);

bh_xhci_status_t xhci_test_submit_plan(xhci_test_env_t *env,
                                       uint8_t slot_id,
                                       uint8_t endpoint_id,
                                       const bh_xhci_transfer_plan_t *plan,
                                       uint64_t timeout_ns,
                                       uint64_t *out_tx_id,
                                       bh_xhci_td_t *out_td);

uint32_t xhci_test_poll(xhci_test_env_t *env, bh_xhci_event_t *out,
                        uint32_t max_events);

#endif /* BHARAT_USB_XHCI_TEST_FIXTURES_H */
