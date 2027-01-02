// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_test_fixtures.h"

static uint64_t submit_tx(xhci_test_env_t *env, bh_xhci_tx_kind_t kind,
                          uint16_t slot, uint8_t ep, uint32_t length,
                          uint64_t timeout_ns, uint64_t trb_addr)
{
    bh_xhci_tx_params_t p;
    uint64_t id = 0u;
    memset(&p, 0, sizeof(p));
    p.kind = kind;
    p.slot_id = slot;
    p.endpoint_id = ep;
    p.length = length;
    p.buffer_dma = (length > 0u) ? XHCI_TEST_BUFFER_DMA : 0u;
    p.timeout_ns = timeout_ns;
    assert(bh_xhci_tx_begin(&env->tx, &p, &id) == BH_XHCI_OK);
    assert(bh_xhci_tx_mark_submitted(&env->tx, id, trb_addr) == BH_XHCI_OK);
    return id;
}

static bh_xhci_transfer_event_t make_te(uint64_t ptr, uint32_t residual,
                                        uint8_t code, uint8_t slot,
                                        uint8_t ep)
{
    bh_xhci_transfer_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.trb_pointer = ptr;
    ev.transfer_length = residual;
    ev.completion_code = code;
    ev.slot_id = slot;
    ev.endpoint_id = ep;
    return ev;
}

static bh_xhci_command_completion_event_t make_cce(uint64_t ptr, uint32_t param,
                                                   uint8_t code, uint8_t slot)
{
    bh_xhci_command_completion_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.command_trb_pointer = ptr;
    ev.completion_parameter = param;
    ev.completion_code = code;
    ev.slot_id = slot;
    return ev;
}

static void test_begin_validation_and_exhaustion(void)
{
    xhci_test_env_t env;
    bh_xhci_tx_params_t p;
    uint64_t id = 0u;
    uint64_t ids[4];

    xhci_test_env_init(&env);
    memset(&p, 0, sizeof(p));
    p.kind = (bh_xhci_tx_kind_t)7;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_INVALID_ARG);
    p.kind = BH_XHCI_TX_KIND_TRANSFER;
    p.slot_id = 0u;
    p.endpoint_id = 1u;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_SLOT);
    p.slot_id = 1u;
    p.endpoint_id = 0u;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_ENDPOINT);
    p.endpoint_id = 32u;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_ENDPOINT);
    p.endpoint_id = 1u;
    p.length = BH_XHCI_MAX_TRANSFER_LENGTH + 1u;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_LENGTH);
    p.length = 1u;
    p.buffer_dma = 0u;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_OVERFLOW);
    p.length = 0u;
    p.buffer_dma = 0u;
    p.kind = BH_XHCI_TX_KIND_COMMAND;
    p.slot_id = 0u;
    p.endpoint_id = 0u;
    p.length = 1u;
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_INVALID_ARG);
    assert(id == 0u);

    /* Unique software transaction identifiers. */
    for (uint32_t i = 0u; i < 4u; i++) {
        memset(&p, 0, sizeof(p));
        p.kind = BH_XHCI_TX_KIND_TRANSFER;
        p.slot_id = 1u;
        p.endpoint_id = 1u;
        p.length = 8u;
        p.buffer_dma = XHCI_TEST_BUFFER_DMA;
        assert(bh_xhci_tx_begin(&env.tx, &p, &ids[i]) == BH_XHCI_OK);
        assert(ids[i] != 0u);
        for (uint32_t j = 0u; j < i; j++) {
            assert(ids[j] != ids[i]);
        }
    }
    assert(bh_xhci_tx_active_count(&env.tx) == 4u);

    /* Fill the 16-entry manager and check exhaustion. */
    for (uint32_t i = 4u; i < XHCI_TEST_TX_CAPACITY; i++) {
        assert(bh_xhci_tx_begin(&env.tx, &p, &ids[i % 4u]) == BH_XHCI_OK);
    }
    assert(bh_xhci_tx_active_count(&env.tx) == XHCI_TEST_TX_CAPACITY);
    assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_ERR_NO_SPACE);

    /* Release one transaction and allocate again. */
    {
        const bh_xhci_transaction_t *first = bh_xhci_tx_find(&env.tx, ids[0]);
        assert(first != NULL);
        assert(first->state == BH_XHCI_TX_PENDING);
        assert(bh_xhci_tx_release(&env.tx, first->id) == BH_XHCI_ERR_BAD_STATE);
        assert(bh_xhci_tx_cancel(&env.tx, first->id) == BH_XHCI_OK);
        assert(bh_xhci_tx_release(&env.tx, first->id) == BH_XHCI_OK);
        assert(bh_xhci_tx_find(&env.tx, first->id) == NULL);
        assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_OK);
        assert(id > ids[1]);
    }
    assert(bh_xhci_tx_find(&env.tx, 0u) == NULL);
    assert(strcmp(bh_xhci_tx_state_string(BH_XHCI_TX_SUBMITTED), "SUBMITTED") ==
           0);
}

static void test_cancel_and_timeout_no_premature_reuse(void)
{
    xhci_test_env_t env;
    uint64_t id;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);
    env.now_ns = 1000u;

    /* Pending transaction cancel is immediate. */
    {
        bh_xhci_tx_params_t p;
        memset(&p, 0, sizeof(p));
        p.kind = BH_XHCI_TX_KIND_TRANSFER;
        p.slot_id = 1u;
        p.endpoint_id = 1u;
        p.length = 8u;
        p.buffer_dma = XHCI_TEST_BUFFER_DMA;
        assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_OK);
        assert(bh_xhci_tx_cancel(&env.tx, id) == BH_XHCI_OK);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_CANCELLED);
        assert(tx->status == BH_XHCI_ERR_CANCELLED);
        assert(bh_xhci_tx_ack_cancel(&env.tx, id, BH_XHCI_OK) ==
               BH_XHCI_ERR_BAD_STATE);
        assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);
    }

    /* Submitted cancel requires controller acknowledgement. */
    id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 64u, 0u, 0x200000ull);
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_ERR_BAD_STATE);
    assert(bh_xhci_tx_cancel(&env.tx, id) == BH_XHCI_IN_PROGRESS);
    tx = bh_xhci_tx_find(&env.tx, id);
    assert(tx->state == BH_XHCI_TX_CANCEL_PENDING);
    assert(tx->status == BH_XHCI_ERR_CANCELLED);
    assert(bh_xhci_tx_cancel(&env.tx, id) == BH_XHCI_IN_PROGRESS);
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_ERR_BAD_STATE);
    /* A non-matching completion must not acknowledge cancellation. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200010ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        uint64_t matched = 0u;
        assert(bh_xhci_tx_on_transfer_event(&env.tx, bh_xhci_tx_generation(&env.tx),
                                            &ev, &matched) ==
               BH_XHCI_ERR_NOT_FOUND);
        assert(matched == 0u);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_CANCEL_PENDING);
    }
    assert(bh_xhci_tx_ack_cancel(&env.tx, id, BH_XHCI_OK) == BH_XHCI_OK);
    tx = bh_xhci_tx_find(&env.tx, id);
    assert(tx->state == BH_XHCI_TX_CANCELLED);
    assert(tx->status == BH_XHCI_ERR_CANCELLED);
    assert(env.tx.cancels_acknowledged >= 1u);
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);

    /* Deadline timeout transitions SUBMITTED -> CANCEL_PENDING only. */
    env.now_ns = 5000u;
    env.timeout_count = 0u;
    id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 32u, 100u,
                   0x200020ull);
    env.now_ns = 5099u;
    assert(bh_xhci_tx_tick(&env.tx) == 0u);
    env.now_ns = 5100u;
    assert(bh_xhci_tx_tick(&env.tx) == 1u);
    tx = bh_xhci_tx_find(&env.tx, id);
    assert(tx->state == BH_XHCI_TX_CANCEL_PENDING);
    assert(tx->status == BH_XHCI_ERR_TIMEOUT);
    assert((tx->flags & BH_XHCI_TX_FLAG_TIMEOUT_NOTIFIED) != 0u);
    assert(env.timeout_count == 1u && env.timeout_ids[0] == id);
    assert(env.tx.timeouts == 1u);
    assert(bh_xhci_tx_tick(&env.tx) == 0u);
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_ERR_BAD_STATE);
    /* Outstanding entry and transaction are still held. */
    assert(bh_xhci_tx_active_count(&env.tx) == 1u);

    /* Matching transfer event after timeout acts as quiescence ack. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200020ull, 32u, BH_XHCI_CC_STOPPED, 1u, 1u);
        uint64_t matched = 0u;
        assert(bh_xhci_tx_on_transfer_event(&env.tx, bh_xhci_tx_generation(&env.tx),
                                            &ev, &matched) == BH_XHCI_OK);
        assert(matched == id);
    }
    tx = bh_xhci_tx_find(&env.tx, id);
    assert(tx->state == BH_XHCI_TX_CANCELLED);
    assert(tx->status == BH_XHCI_ERR_CANCELLED);
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);

    /* Pending transaction deadline fails it with TIMEOUT. */
    env.timeout_count = 0u;
    {
        bh_xhci_tx_params_t p;
        memset(&p, 0, sizeof(p));
        p.kind = BH_XHCI_TX_KIND_TRANSFER;
        p.slot_id = 1u;
        p.endpoint_id = 1u;
        p.length = 8u;
        p.buffer_dma = XHCI_TEST_BUFFER_DMA;
        p.timeout_ns = 50u;
        env.now_ns = 6000u;
        assert(bh_xhci_tx_begin(&env.tx, &p, &id) == BH_XHCI_OK);
        env.now_ns = 6050u;
        assert(bh_xhci_tx_tick(&env.tx) == 1u);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_FAILED);
        assert(tx->status == BH_XHCI_ERR_TIMEOUT);
        assert(env.timeout_count == 1u);
        assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);
    }
}

static void test_transfer_ownership_and_errors(void)
{
    xhci_test_env_t env;
    uint64_t id;
    uint64_t matched = 0u;
    uint64_t gen;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);
    gen = bh_xhci_tx_generation(&env.tx);
    id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 100u, 0u,
                   0x200040ull);

    /* Invalid address must not reclaim the transaction. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200050ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_NOT_FOUND);
        assert(matched == 0u);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
        assert(env.tx.invalid_events >= 1u);
    }
    /* Valid address, wrong slot must not reclaim. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_SUCCESS, 2u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_NOT_FOUND);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }
    /* Valid address and slot, wrong endpoint must not reclaim. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 2u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_NOT_FOUND);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }
    /* Residual larger than transfer length rejected as malformed. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 101u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        uint64_t malformed_before = env.tx.malformed_events;
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_LENGTH);
        assert(env.tx.malformed_events == malformed_before + 1u);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
        assert(tx->bytes_transferred == 0u);
    }
    /* Wrong completion-code family rejected. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_COMMAND_RING_STOPPED, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_COMPLETION_CODE);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }
    /* Event Data flag rejected (not a TRB address). */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        ev.event_data = true;
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_UNSUPPORTED);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }
    /* Wrong event generation rejected before lookup. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen + 1u, &ev, &matched) ==
               BH_XHCI_ERR_STALE);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }

    /* Correct ownership validation completes the transfer. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_OK);
        assert(matched == id);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->bytes_transferred == 100u);
        assert(tx->status == BH_XHCI_OK);
        assert((tx->flags & BH_XHCI_TX_FLAG_SHORT_PACKET) == 0u);
    }
    /* Duplicate completion is rejected and does not release the entry. */
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200040ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        uint64_t dup_before = env.tx.duplicate_events;
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_DUPLICATE);
        assert(env.tx.duplicate_events == dup_before + 1u);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
    }
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);

    /* Short packet handling. */
    id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 100u, 0u,
                   0x200080ull);
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200080ull, 20u, BH_XHCI_CC_SHORT_PACKET, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_OK);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->bytes_transferred == 80u);
        assert((tx->flags & BH_XHCI_TX_FLAG_SHORT_PACKET) != 0u);
    }
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);
    id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 100u, 0u,
                   0x200090ull);
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200090ull, 5u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_OK);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->bytes_transferred == 95u);
        assert((tx->flags & BH_XHCI_TX_FLAG_SHORT_PACKET) != 0u);
    }
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);

    /* Stall error propagates as FAILED/STALL. */
    id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 64u, 0u,
                   0x2000A0ull);
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x2000A0ull, 0u, BH_XHCI_CC_STALL_ERROR, 1u, 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_OK);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_FAILED);
        assert(tx->status == BH_XHCI_ERR_STALL);
        assert(tx->completion_code == BH_XHCI_CC_STALL_ERROR);
    }
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);
    assert(bh_xhci_tx_active_count(&env.tx) == 0u);
}

static void test_command_completions(void)
{
    xhci_test_env_t env;
    uint64_t id;
    uint64_t matched = 0u;
    uint64_t gen;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);
    gen = bh_xhci_tx_generation(&env.tx);

    id = submit_tx(&env, BH_XHCI_TX_KIND_COMMAND, 0u, 0u, 0u, 0u,
                   0x100000ull);
    /* Short Packet code is transfer-only and rejected for commands. */
    {
        bh_xhci_command_completion_event_t ev =
            make_cce(0x100000ull, 0u, BH_XHCI_CC_SHORT_PACKET, 0u);
        assert(bh_xhci_tx_on_command_completion(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_COMPLETION_CODE);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }
    {
        bh_xhci_command_completion_event_t ev =
            make_cce(0x100000ull, 0xAAu, BH_XHCI_CC_SUCCESS, 3u);
        assert(bh_xhci_tx_on_command_completion(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_OK);
        assert(matched == id);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->slot_id == 3u);
    }
    {
        bh_xhci_command_completion_event_t ev =
            make_cce(0x100000ull, 0xAAu, BH_XHCI_CC_SUCCESS, 3u);
        assert(bh_xhci_tx_on_command_completion(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_DUPLICATE);
    }
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);

    /* Slot ownership is validated for commands with a known slot. */
    id = submit_tx(&env, BH_XHCI_TX_KIND_COMMAND, 3u, 0u, 0u, 0u,
                   0x100010ull);
    {
        bh_xhci_command_completion_event_t ev =
            make_cce(0x100010ull, 0u, BH_XHCI_CC_SUCCESS, 4u);
        assert(bh_xhci_tx_on_command_completion(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_ERR_NOT_FOUND);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
    }
    {
        bh_xhci_command_completion_event_t ev =
            make_cce(0x100010ull, 0u, BH_XHCI_CC_PARAMETER_ERROR, 3u);
        assert(bh_xhci_tx_on_command_completion(&env.tx, gen, &ev, &matched) ==
               BH_XHCI_OK);
        tx = bh_xhci_tx_find(&env.tx, id);
        assert(tx->state == BH_XHCI_TX_FAILED);
        assert(tx->status == BH_XHCI_ERR_PARAMETER);
        assert(tx->completion_code == BH_XHCI_CC_PARAMETER_ERROR);
    }
    assert(bh_xhci_tx_release(&env.tx, id) == BH_XHCI_OK);
}

static void test_concurrent_out_of_order_and_reset(void)
{
    xhci_test_env_t env;
    uint64_t ids[3];
    uint64_t matched = 0u;
    uint64_t old_gen;
    uint64_t new_id;
    const bh_xhci_transaction_t *tx;

    xhci_test_env_init(&env);
    ids[0] = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 32u, 0u,
                       0x200100ull);
    ids[1] = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 2u, 48u, 0u,
                       0x200110ull);
    ids[2] = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 2u, 1u, 64u, 0u,
                       0x200120ull);
    assert(ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]);
    for (int i = 2; i >= 0; i--) {
        bh_xhci_transfer_event_t ev = make_te(0x200100ull + (uint64_t)i * 16u,
                                              0u, BH_XHCI_CC_SUCCESS,
                                              (i == 2) ? 2u : 1u,
                                              (i == 1) ? 2u : 1u);
        assert(bh_xhci_tx_on_transfer_event(&env.tx,
                                            bh_xhci_tx_generation(&env.tx),
                                            &ev, &matched) == BH_XHCI_OK);
        assert(matched == ids[i]);
        tx = bh_xhci_tx_find(&env.tx, ids[i]);
        assert(tx->state == BH_XHCI_TX_COMPLETED);
        assert(tx->bytes_transferred == (uint32_t)(32u + (uint32_t)i * 16u));
    }
    for (uint32_t i = 0u; i < 3u; i++) {
        assert(bh_xhci_tx_release(&env.tx, ids[i]) == BH_XHCI_OK);
    }
    assert(bh_xhci_tx_active_count(&env.tx) == 0u);

    /* Reset invalidates outstanding requests and bumps generation. */
    old_gen = bh_xhci_tx_generation(&env.tx);
    ids[0] = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 64u, 0u,
                       0x200200ull);
    assert(bh_xhci_tx_on_controller_reset(&env.tx) == 1u);
    assert(bh_xhci_tx_generation(&env.tx) != old_gen);
    assert(env.tx.reset_invalidations == 1u);
    tx = bh_xhci_tx_find(&env.tx, ids[0]);
    assert(tx->state == BH_XHCI_TX_CONTROLLER_RESET);
    assert(tx->status == BH_XHCI_ERR_RESET);

    /* New generation may reuse the same TRB address and ownership. */
    new_id = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 64u, 0u,
                       0x200200ull);
    assert(new_id > ids[0]);
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200200ull, 0u, BH_XHCI_CC_SUCCESS, 1u, 1u);
        /* Stale-generation completion must not touch the new transaction. */
        assert(bh_xhci_tx_on_transfer_event(&env.tx, old_gen, &ev, &matched) ==
               BH_XHCI_ERR_STALE);
        tx = bh_xhci_tx_find(&env.tx, new_id);
        assert(tx->state == BH_XHCI_TX_SUBMITTED);
        assert(env.tx.stale_events >= 1u);
        /* Current-generation completion succeeds. */
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_tx_generation(&env.tx), &ev, &matched) ==
               BH_XHCI_OK);
        assert(matched == new_id);
    }
    assert(bh_xhci_tx_release(&env.tx, ids[0]) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, new_id) == BH_XHCI_OK);

    /* Slot disconnect fails only transactions owned by that slot. */
    ids[0] = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 1u, 1u, 16u, 0u,
                       0x200300ull);
    ids[1] = submit_tx(&env, BH_XHCI_TX_KIND_TRANSFER, 2u, 1u, 16u, 0u,
                       0x200310ull);
    assert(bh_xhci_tx_on_slot_disconnect(&env.tx, 1u) == 1u);
    tx = bh_xhci_tx_find(&env.tx, ids[0]);
    assert(tx->state == BH_XHCI_TX_FAILED);
    assert(tx->status == BH_XHCI_ERR_DISCONNECTED);
    tx = bh_xhci_tx_find(&env.tx, ids[1]);
    assert(tx->state == BH_XHCI_TX_SUBMITTED);
    {
        bh_xhci_transfer_event_t ev =
            make_te(0x200310ull, 0u, BH_XHCI_CC_SUCCESS, 2u, 1u);
        assert(bh_xhci_tx_on_transfer_event(
                   &env.tx, bh_xhci_tx_generation(&env.tx), &ev, &matched) ==
               BH_XHCI_OK);
        assert(matched == ids[1]);
    }
    assert(bh_xhci_tx_release(&env.tx, ids[0]) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env.tx, ids[1]) == BH_XHCI_OK);
}

int main(void)
{
    test_begin_validation_and_exhaustion();
    test_cancel_and_timeout_no_premature_reuse();
    test_transfer_ownership_and_errors();
    test_command_completions();
    test_concurrent_out_of_order_and_reset();
    printf("PASS: test_xhci_transaction\n");
    return 0;
}
