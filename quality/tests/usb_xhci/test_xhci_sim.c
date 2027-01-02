// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_test_fixtures.h"

static void encode_cmd_enable(bh_xhci_trb_t *trb)
{
    bh_xhci_enable_slot_trb_t en;
    memset(&en, 0, sizeof(en));
    en.slot_type = 1u;
    assert(bh_xhci_trb_encode_enable_slot(&en, 0u, trb) == BH_XHCI_OK);
}

static void encode_cmd_address(bh_xhci_trb_t *trb, uint8_t slot)
{
    bh_xhci_address_device_trb_t a;
    memset(&a, 0, sizeof(a));
    a.input_context = 0x600000ull;
    a.slot_id = slot;
    assert(bh_xhci_trb_encode_address_device(&a, 0u, trb) == BH_XHCI_OK);
}

static void encode_cmd_config(bh_xhci_trb_t *trb, uint8_t slot)
{
    bh_xhci_configure_endpoint_trb_t c;
    memset(&c, 0, sizeof(c));
    c.input_context = 0x610000ull;
    c.slot_id = slot;
    assert(bh_xhci_trb_encode_configure_endpoint(&c, 0u, trb) == BH_XHCI_OK);
}

static void encode_cmd_stop(bh_xhci_trb_t *trb, uint8_t slot, uint8_t ep)
{
    bh_xhci_stop_endpoint_trb_t s;
    memset(&s, 0, sizeof(s));
    s.slot_id = slot;
    s.endpoint_id = ep;
    assert(bh_xhci_trb_encode_stop_endpoint(&s, 0u, trb) == BH_XHCI_OK);
}

static void encode_cmd_reset_ep(bh_xhci_trb_t *trb, uint8_t slot, uint8_t ep)
{
    bh_xhci_reset_endpoint_trb_t r;
    memset(&r, 0, sizeof(r));
    r.slot_id = slot;
    r.endpoint_id = ep;
    assert(bh_xhci_trb_encode_reset_endpoint(&r, 0u, trb) == BH_XHCI_OK);
}

static void encode_cmd_set_dequeue(bh_xhci_trb_t *trb, uint8_t slot, uint8_t ep,
                                   uint64_t ptr, bool dcs)
{
    bh_xhci_set_tr_dequeue_trb_t d;
    memset(&d, 0, sizeof(d));
    d.dequeue_pointer = ptr;
    d.dcs = dcs;
    d.slot_id = slot;
    d.endpoint_id = ep;
    assert(bh_xhci_trb_encode_set_tr_dequeue(&d, 0u, trb) == BH_XHCI_OK);
}

static void encode_cmd_disable(bh_xhci_trb_t *trb, uint8_t slot)
{
    bh_xhci_disable_slot_trb_t d;
    memset(&d, 0, sizeof(d));
    d.slot_id = slot;
    assert(bh_xhci_trb_encode_disable_slot(&d, 0u, trb) == BH_XHCI_OK);
}

static uint64_t run_cmd_expect(xhci_test_env_t *env, const bh_xhci_trb_t *trb,
                               uint16_t tx_slot, uint8_t expect_code,
                               uint8_t *out_event_slot)
{
    uint64_t tx_id = 0u;
    bh_xhci_td_t td;
    bh_xhci_event_t events[8];
    uint32_t count;
    uint64_t matched = 0u;
    const bh_xhci_transaction_t *tx;

    assert(xhci_test_submit_cmd(env, trb, tx_slot, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_command(&env->sim) == BH_XHCI_OK);
    count = xhci_test_poll(env, events, 8u);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_COMMAND_COMPLETION);
    assert(events[0].decode_status == BH_XHCI_OK);
    assert(events[0].u.command.completion_code == expect_code);
    assert(bh_xhci_tx_on_command_completion(
               &env->tx, bh_xhci_sim_generation(&env->sim),
               &events[0].u.command, &matched) == BH_XHCI_OK);
    assert(matched == tx_id);
    tx = bh_xhci_tx_find(&env->tx, tx_id);
    assert(tx != NULL);
    if (expect_code == (uint8_t)BH_XHCI_CC_SUCCESS) {
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->status == BH_XHCI_OK);
    } else {
        assert(tx->state == BH_XHCI_TX_FAILED);
        assert(tx->status != BH_XHCI_OK);
    }
    if (out_event_slot != NULL) {
        *out_event_slot = events[0].u.command.slot_id;
    }
    assert(bh_xhci_ring_retire_td(&env->cmd_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env->tx, tx_id) == BH_XHCI_OK);
    return tx_id;
}

static uint8_t setup_slot(xhci_test_env_t *env)
{
    bh_xhci_trb_t cmd;
    uint8_t slot = 0u;
    encode_cmd_enable(&cmd);
    (void)run_cmd_expect(env, &cmd, 0u, (uint8_t)BH_XHCI_CC_SUCCESS, &slot);
    assert(slot == 1u);
    encode_cmd_address(&cmd, slot);
    (void)run_cmd_expect(env, &cmd, slot, (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    encode_cmd_config(&cmd, slot);
    (void)run_cmd_expect(env, &cmd, slot, (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    return slot;
}

static void test_command_sequence(void)
{
    xhci_test_env_t env;
    bh_xhci_trb_t cmd;
    uint8_t slot;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);
    assert(env.sim.slot_state[slot] == 3u);
    assert(env.sim.commands_processed == 3u);

    encode_cmd_stop(&cmd, slot, 1u);
    (void)run_cmd_expect(&env, &cmd, slot, (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    assert(env.sim.eps[0].stopped);
    encode_cmd_reset_ep(&cmd, slot, 1u);
    (void)run_cmd_expect(&env, &cmd, slot, (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    assert(!env.sim.eps[0].stopped && !env.sim.eps[0].halted);
    encode_cmd_set_dequeue(&cmd, slot, 1u, XHCI_TEST_XFER_DMA, true);
    (void)run_cmd_expect(&env, &cmd, slot, (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    assert(env.sim.eps[0].dequeue_index == 0u);
    assert(env.sim.eps[0].ccs == 1u);
    encode_cmd_disable(&cmd, slot);
    (void)run_cmd_expect(&env, &cmd, slot, (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    assert(env.sim.slot_state[slot] == 0u);
}

static void test_transfer_bulk_and_wraparound(void)
{
    xhci_test_env_t env;
    uint8_t slot;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);
    for (uint32_t i = 0u; i < 12u; i++) {
        bh_xhci_trb_t trb;
        bh_xhci_td_t td;
        uint64_t tx_id = 0u;
        uint64_t matched = 0u;
        bh_xhci_event_t events[4];
        uint32_t count;
        bool dir_in = (i & 1u) != 0u;
        uint32_t length = 64u + i;
        assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, length, dir_in, 0u,
                                    &trb) == BH_XHCI_OK);
        assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, length, 0u,
                                     &tx_id, &td) == BH_XHCI_OK);
        assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
        count = xhci_test_poll(&env, events, 4u);
        assert(count == 1u);
        assert(events[0].kind == BH_XHCI_EVENT_TRANSFER);
        assert(events[0].decode_status == BH_XHCI_OK);
        assert(events[0].u.transfer.completion_code ==
               (uint8_t)BH_XHCI_CC_SUCCESS);
        assert(events[0].u.transfer.transfer_length == 0u);
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_sim_generation(&env.sim),
                   &events[0].u.transfer, &matched) == BH_XHCI_OK);
        assert(matched == tx_id);
        const bh_xhci_transaction_t *tx = bh_xhci_tx_find(&env.tx, tx_id);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->bytes_transferred == length);
        assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
        assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
    }
    assert(env.sim.transfers_processed == 12u);
    assert(env.xfer_ring.wraps >= 1u);
    assert(bh_xhci_ring_is_empty(&env.xfer_ring));
    assert(bh_xhci_tx_active_count(&env.tx) == 0u);
}

static void test_short_stall_error_delayed(void)
{
    xhci_test_env_t env;
    uint8_t slot;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;
    uint64_t tx_id;
    uint64_t matched;
    bh_xhci_event_t events[4];
    uint32_t count;
    const bh_xhci_transaction_t *tx;
    bh_xhci_sim_transfer_result_t res;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);

    /* Short packet. */
    memset(&res, 0, sizeof(res));
    res.completion_code = (uint8_t)BH_XHCI_CC_SHORT_PACKET;
    res.residual = 10u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 64u, true, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 64u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
    assert(events[0].u.transfer.completion_code ==
           (uint8_t)BH_XHCI_CC_SHORT_PACKET);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    assert(matched == tx_id);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_COMPLETED);
    assert(tx->bytes_transferred == 54u);
    assert((tx->flags & BH_XHCI_TX_FLAG_SHORT_PACKET) != 0u);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Success code with residual also reports a short transfer. */
    memset(&res, 0, sizeof(res));
    res.residual = 5u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_COMPLETED);
    assert(tx->bytes_transferred == 27u);
    assert((tx->flags & BH_XHCI_TX_FLAG_SHORT_PACKET) != 0u);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Endpoint stall halts the endpoint until Reset Endpoint. */
    memset(&res, 0, sizeof(res));
    res.completion_code = (uint8_t)BH_XHCI_CC_STALL_ERROR;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(events[0].u.transfer.completion_code ==
           (uint8_t)BH_XHCI_CC_STALL_ERROR);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_FAILED);
    assert(tx->status == BH_XHCI_ERR_STALL);
    assert(env.sim.eps[0].halted);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* A queued transfer is not consumed while the endpoint is halted. */
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 4u) == 0u);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);
    {
        bh_xhci_trb_t cmd;
        encode_cmd_reset_ep(&cmd, slot, 1u);
        (void)run_cmd_expect(&env, &cmd, slot,
                             (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    }
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    assert(matched == tx_id);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Controller/USB transaction error. */
    memset(&res, 0, sizeof(res));
    res.completion_code = (uint8_t)BH_XHCI_CC_USB_TRANSACTION_ERROR;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_FAILED);
    assert(tx->status == BH_XHCI_ERR_USB_TRANSACTION);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Delayed completion. */
    memset(&res, 0, sizeof(res));
    res.delay_ns = 1000u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 4u) == 0u);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);
    assert(bh_xhci_sim_advance_ns(&env.sim, 999u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 4u) == 0u);
    assert(bh_xhci_sim_advance_ns(&env.sim, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    assert(matched == tx_id);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
}

static void test_duplicates_and_invalid_completions(void)
{
    xhci_test_env_t env;
    uint8_t slot;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;
    uint64_t tx_id;
    uint64_t matched;
    bh_xhci_event_t events[4];
    uint32_t count;
    bh_xhci_sim_transfer_result_t res;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);

    /* Duplicate completion is emitted twice and rejected the second time. */
    memset(&res, 0, sizeof(res));
    res.duplicate = true;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 2u);
    assert(events[0].decode_status == BH_XHCI_OK);
    assert(events[1].decode_status == BH_XHCI_OK);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_OK);
    assert(matched == tx_id);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[1].u.transfer, &matched) ==
           BH_XHCI_ERR_DUPLICATE);
    assert(env.tx.duplicate_events == 1u);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Corrupt address: must not reclaim the transaction. */
    memset(&res, 0, sizeof(res));
    res.corrupt_address = true;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
    assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                        bh_xhci_sim_generation(&env.sim),
                                        &events[0].u.transfer, &matched) ==
           BH_XHCI_ERR_NOT_FOUND);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_SUBMITTED);
    assert(env.xfer_ring.active_count == 1u);
    /* Complete with a manually constructed valid event. */
    {
        bh_xhci_transfer_event_t good;
        memset(&good, 0, sizeof(good));
        good.trb_pointer = td.last_trb_dma;
        good.completion_code = BH_XHCI_CC_SUCCESS;
        good.slot_id = slot;
        good.endpoint_id = 1u;
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_sim_generation(&env.sim), &good,
                   &matched) == BH_XHCI_OK);
    }
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Corrupt slot and corrupt endpoint. */
    for (uint32_t mode = 0u; mode < 2u; mode++) {
        memset(&res, 0, sizeof(res));
        if (mode == 0u) {
            res.corrupt_slot = true;
        } else {
            res.corrupt_endpoint = true;
        }
        assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
               BH_XHCI_OK);
        assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u,
                                    &trb) == BH_XHCI_OK);
        assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id,
                                     &td) == BH_XHCI_OK);
        assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
        count = xhci_test_poll(&env, events, 4u);
        assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_sim_generation(&env.sim),
                   &events[0].u.transfer, &matched) == BH_XHCI_ERR_NOT_FOUND);
        assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);
        {
            bh_xhci_transfer_event_t good;
            memset(&good, 0, sizeof(good));
            good.trb_pointer = td.last_trb_dma;
            good.completion_code = BH_XHCI_CC_SUCCESS;
            good.slot_id = slot;
            good.endpoint_id = 1u;
            assert(bh_xhci_tx_on_transfer_event(
                       &env.tx, bh_xhci_sim_generation(&env.sim), &good,
                       &matched) == BH_XHCI_OK);
        }
        assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
        assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
    }

    /* Malformed completion code: event rejected by event ring consumer. */
    memset(&res, 0, sizeof(res));
    res.corrupt_code = true;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_TRANSFER);
    assert(events[0].decode_status == BH_XHCI_ERR_COMPLETION_CODE);
    assert(env.ev_ring.events_malformed >= 1u);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);
    {
        bh_xhci_transfer_event_t good;
        memset(&good, 0, sizeof(good));
        good.trb_pointer = td.last_trb_dma;
        good.completion_code = BH_XHCI_CC_SUCCESS;
        good.slot_id = slot;
        good.endpoint_id = 1u;
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_sim_generation(&env.sim), &good,
                   &matched) == BH_XHCI_OK);
    }
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Unknown event type rejected by event ring consumer. */
    memset(&res, 0, sizeof(res));
    res.unknown_event_type = true;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_UNKNOWN);
    assert(events[0].decode_status == BH_XHCI_ERR_UNSUPPORTED);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);
    {
        bh_xhci_transfer_event_t good;
        memset(&good, 0, sizeof(good));
        good.trb_pointer = td.last_trb_dma;
        good.completion_code = BH_XHCI_CC_SUCCESS;
        good.slot_id = slot;
        good.endpoint_id = 1u;
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_sim_generation(&env.sim), &good,
                   &matched) == BH_XHCI_OK);
    }
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Residual larger than transfer length rejected by manager. */
    memset(&res, 0, sizeof(res));
    res.residual = 100u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 16u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 16u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
    assert(bh_xhci_tx_on_transfer_event(
               &env.tx, bh_xhci_sim_generation(&env.sim),
               &events[0].u.transfer, &matched) == BH_XHCI_ERR_LENGTH);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);
    {
        bh_xhci_transfer_event_t good;
        memset(&good, 0, sizeof(good));
        good.trb_pointer = td.last_trb_dma;
        good.completion_code = BH_XHCI_CC_SUCCESS;
        good.slot_id = slot;
        good.endpoint_id = 1u;
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_sim_generation(&env.sim), &good,
                   &matched) == BH_XHCI_OK);
    }
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
}

static void test_reset_and_stale_generation(void)
{
    xhci_test_env_t env;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;
    uint64_t tx_id;
    uint64_t matched;
    bh_xhci_event_t events[4];
    uint32_t count;
    bh_xhci_sim_transfer_result_t res;
    uint64_t old_gen;
    uint8_t slot;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);
    old_gen = bh_xhci_sim_generation(&env.sim);

    memset(&res, 0, sizeof(res));
    res.delay_ns = 5000u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 4u) == 0u);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_SUBMITTED);

    /* Controller reset drops pending work and bumps generation. */
    assert(bh_xhci_sim_controller_reset(&env.sim) == BH_XHCI_OK);
    assert(bh_xhci_sim_generation(&env.sim) != old_gen);
    assert(bh_xhci_tx_on_controller_reset(&env.tx) == 1u);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state ==
           BH_XHCI_TX_CONTROLLER_RESET);
    assert(bh_xhci_ring_reset(&env.cmd_ring) == BH_XHCI_OK);
    assert(bh_xhci_ring_reset(&env.xfer_ring) == BH_XHCI_OK);
    assert(bh_xhci_event_ring_reset(&env.ev_ring) == BH_XHCI_OK);
    assert(bh_xhci_sim_advance_ns(&env.sim, 10000u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 4u) == 0u);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Re-enable the slot in the new generation. */
    slot = setup_slot(&env);
    memset(&res, 0, sizeof(res));
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);

    /* A stale-generation completion for the reused address is rejected. */
    {
        bh_xhci_transfer_event_t stale;
        memset(&stale, 0, sizeof(stale));
        stale.trb_pointer = td.last_trb_dma;
        stale.completion_code = BH_XHCI_CC_SUCCESS;
        stale.slot_id = slot;
        stale.endpoint_id = 1u;
        assert(bh_xhci_tx_on_transfer_event(&env.tx, old_gen, &stale,
                                            &matched) == BH_XHCI_ERR_STALE);
        assert(bh_xhci_tx_find(&env.tx, tx_id)->state ==
               BH_XHCI_TX_SUBMITTED);
    }

    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
    assert(bh_xhci_tx_on_transfer_event(
               &env.tx, bh_xhci_sim_generation(&env.sim),
               &events[0].u.transfer, &matched) == BH_XHCI_OK);
    assert(matched == tx_id);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
}

static void test_disconnect(void)
{
    xhci_test_env_t env;
    uint8_t slot;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;
    uint64_t tx_id;
    bh_xhci_event_t events[4];
    uint32_t count;
    bh_xhci_sim_transfer_result_t res;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);
    memset(&res, 0, sizeof(res));
    res.delay_ns = 1000u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 32u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 32u, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    assert(bh_xhci_sim_disconnect(&env.sim, slot, 2u) == BH_XHCI_OK);
    assert(env.sim.slot_state[slot] == 0u);
    assert(bh_xhci_tx_on_slot_disconnect(&env.tx, slot) == 1u);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->state == BH_XHCI_TX_FAILED);
    assert(bh_xhci_tx_find(&env.tx, tx_id)->status ==
           BH_XHCI_ERR_DISCONNECTED);
    assert(bh_xhci_sim_advance_ns(&env.sim, 5000u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_PORT_STATUS_CHANGE);
    assert(events[0].decode_status == BH_XHCI_OK);
    assert(events[0].u.port.port_id == 2u);
    assert(events[0].u.port.completion_code ==
           (uint8_t)BH_XHCI_CC_SUCCESS);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
}

static void test_cancel_and_reclamation(void)
{
    xhci_test_env_t env;
    uint8_t slot;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;
    uint64_t tx_id;
    bh_xhci_event_t events[4];
    uint32_t count;
    bh_xhci_sim_transfer_result_t res;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);
    slot = setup_slot(&env);
    env.now_ns = 1000u;

    memset(&res, 0, sizeof(res));
    res.delay_ns = 5000u;
    assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u, &res) ==
           BH_XHCI_OK);
    assert(bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, 64u, false, 0u, &trb) ==
           BH_XHCI_OK);
    assert(xhci_test_submit_xfer(&env, slot, 1u, &trb, 64u, 100u,
                                 &tx_id, &td) == BH_XHCI_OK);
    assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 4u) == 0u);

    /* Timeout only requests cancellation; entry and ring slot stay owned. */
    env.now_ns = 1100u;
    assert(bh_xhci_tx_tick(&env.tx) == 1u);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_CANCEL_PENDING);
    assert(tx->status == BH_XHCI_ERR_TIMEOUT);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_ERR_BAD_STATE);
    assert(env.xfer_ring.active_count == 1u);
    assert(env.timeout_count == 1u && env.timeout_ids[0] == tx_id);

    /* Stop Endpoint command cancels pending controller work and completes. */
    {
        bh_xhci_trb_t cmd;
        encode_cmd_stop(&cmd, slot, 1u);
        (void)run_cmd_expect(&env, &cmd, slot,
                             (uint8_t)BH_XHCI_CC_SUCCESS, NULL);
    }
    assert(env.sim.eps[0].stopped);

    /* Controller acknowledgement allows reclamation. */
    assert(bh_xhci_tx_ack_cancel(&env.tx, tx_id, BH_XHCI_OK) == BH_XHCI_OK);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_CANCELLED);
    assert(tx->status == BH_XHCI_ERR_CANCELLED);
    assert(bh_xhci_ring_retire_td(&env.xfer_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
    assert(bh_xhci_ring_is_empty(&env.xfer_ring));

    /* Old delayed completion was dropped by Stop Endpoint. */
    assert(bh_xhci_sim_advance_ns(&env.sim, 10000u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 4u);
    assert(count == 0u);
}

static void test_command_faults(void)
{
    xhci_test_env_t env;
    bh_xhci_trb_t cmd;
    bh_xhci_sim_command_result_t res;
    uint64_t tx_id;
    bh_xhci_td_t td;
    bh_xhci_event_t events[8];
    uint32_t count;
    uint64_t matched;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);

    /* Command error propagates. */
    memset(&res, 0, sizeof(res));
    res.completion_code = (uint8_t)BH_XHCI_CC_PARAMETER_ERROR;
    assert(bh_xhci_sim_push_command_result(&env.sim, &res) == BH_XHCI_OK);
    encode_cmd_enable(&cmd);
    (void)run_cmd_expect(&env, &cmd, 0u, (uint8_t)BH_XHCI_CC_PARAMETER_ERROR,
                         NULL);
    assert(env.tx.failed >= 1u);

    /* Delayed command completion. */
    memset(&res, 0, sizeof(res));
    res.delay_ns = 500u;
    assert(bh_xhci_sim_push_command_result(&env.sim, &res) == BH_XHCI_OK);
    encode_cmd_enable(&cmd);
    assert(xhci_test_submit_cmd(&env, &cmd, 0u, 0u, &tx_id, &td) == BH_XHCI_OK);
    assert(bh_xhci_sim_ring_command(&env.sim) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 8u) == 0u);
    assert(bh_xhci_sim_advance_ns(&env.sim, 499u) == BH_XHCI_OK);
    assert(xhci_test_poll(&env, events, 8u) == 0u);
    assert(bh_xhci_sim_advance_ns(&env.sim, 1u) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 8u);
    assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
    assert(events[0].u.command.slot_id == 1u);
    assert(bh_xhci_tx_on_command_completion(
               &env.tx, bh_xhci_sim_generation(&env.sim),
               &events[0].u.command, &matched) == BH_XHCI_OK);
    assert(matched == tx_id);
    assert(bh_xhci_ring_retire_td(&env.cmd_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Duplicate command completion. */
    memset(&res, 0, sizeof(res));
    res.duplicate = true;
    assert(bh_xhci_sim_push_command_result(&env.sim, &res) == BH_XHCI_OK);
    encode_cmd_enable(&cmd);
    assert(xhci_test_submit_cmd(&env, &cmd, 0u, 0u, &tx_id, &td) == BH_XHCI_OK);
    assert(bh_xhci_sim_ring_command(&env.sim) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 8u);
    assert(count == 2u);
    assert(bh_xhci_tx_on_command_completion(
               &env.tx, bh_xhci_sim_generation(&env.sim),
               &events[0].u.command, &matched) == BH_XHCI_OK);
    assert(matched == tx_id);
    assert(bh_xhci_tx_on_command_completion(
               &env.tx, bh_xhci_sim_generation(&env.sim),
               &events[1].u.command, &matched) == BH_XHCI_ERR_DUPLICATE);
    assert(bh_xhci_ring_retire_td(&env.cmd_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);

    /* Corrupt command completion address does not complete the command. */
    memset(&res, 0, sizeof(res));
    res.corrupt_address = true;
    assert(bh_xhci_sim_push_command_result(&env.sim, &res) == BH_XHCI_OK);
    encode_cmd_enable(&cmd);
    assert(xhci_test_submit_cmd(&env, &cmd, 0u, 0u, &tx_id, &td) == BH_XHCI_OK);
    assert(bh_xhci_sim_ring_command(&env.sim) == BH_XHCI_OK);
    count = xhci_test_poll(&env, events, 8u);
    assert(count == 1u && events[0].decode_status == BH_XHCI_OK);
    assert(bh_xhci_tx_on_command_completion(
               &env.tx, bh_xhci_sim_generation(&env.sim),
               &events[0].u.command, &matched) == BH_XHCI_ERR_NOT_FOUND);
    tx = bh_xhci_tx_find(&env.tx, tx_id);
    assert(tx->state == BH_XHCI_TX_SUBMITTED);
    /* Correct completion manually. */
    {
        bh_xhci_command_completion_event_t good;
        memset(&good, 0, sizeof(good));
        good.command_trb_pointer = td.last_trb_dma;
        good.completion_code = BH_XHCI_CC_SUCCESS;
        good.slot_id = 1u;
        assert(bh_xhci_tx_on_command_completion(
                   &env.tx, bh_xhci_sim_generation(&env.sim), &good,
                   &matched) == BH_XHCI_OK);
    }
    assert(bh_xhci_ring_retire_td(&env.cmd_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, tx_id) == BH_XHCI_OK);
}

int main(void)
{
    test_command_sequence();
    test_transfer_bulk_and_wraparound();
    test_short_stall_error_delayed();
    test_duplicates_and_invalid_completions();
    test_reset_and_stale_generation();
    test_disconnect();
    test_cancel_and_reclamation();
    test_command_faults();
    printf("PASS: test_xhci_sim\n");
    return 0;
}
