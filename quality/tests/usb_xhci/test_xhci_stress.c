// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_ring.h"
#include "xhci_test_fixtures.h"
#include "xhci_transaction.h"

static uint32_t next_rng(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static uint64_t g_stress_now = 0u;

static uint64_t stress_now_ns(void *ctx)
{
    (void)ctx;
    return g_stress_now;
}

static uint64_t deadline_of(uint64_t timeout_ns)
{
    if (UINT64_MAX - g_stress_now < timeout_ns) {
        return UINT64_MAX;
    }
    return g_stress_now + timeout_ns;
}

typedef struct {
    bool active;
    uint64_t tx_id;
    bh_xhci_td_t td;
    uint32_t length;
    uint64_t deadline_ns;
} stress_entry_t;

static void phase1_random_ring_transaction(uint32_t *rng)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[4];
    uint8_t active[4];
    bh_xhci_ring_config_t rcfg;
    bh_xhci_transaction_t entries[4];
    bh_xhci_tx_manager_t mgr;
    bh_xhci_tx_manager_config_t tcfg;
    bh_xhci_clock_ops_t clock;
    stress_entry_t tracked[4];
    uint32_t completed_ops = 0u;

    memset(&clock, 0, sizeof(clock));
    clock.now_ns = stress_now_ns;
    g_stress_now = 1000u;

    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.trbs = trbs;
    rcfg.slot_active = active;
    rcfg.dma_base = 0x100000ull;
    rcfg.trb_count = 4u;
    rcfg.kind = BH_XHCI_RING_TRANSFER;
    assert(bh_xhci_ring_init(&ring, &rcfg) == BH_XHCI_OK);

    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.entries = entries;
    tcfg.capacity = 4u;
    tcfg.clock = &clock;
    assert(bh_xhci_tx_init(&mgr, &tcfg) == BH_XHCI_OK);
    memset(tracked, 0, sizeof(tracked));

    for (uint32_t i = 0u; i < 10000u; i++) {
        uint32_t op = next_rng(rng) % 6u;
        uint32_t tracked_count = 0u;
        for (uint32_t k = 0u; k < 4u; k++) {
            if (tracked[k].active) {
                tracked_count++;
            }
        }
        assert(ring.active_count == tracked_count);
        assert(bh_xhci_tx_active_count(&mgr) == tracked_count);

        if (op == 0u) {
            /* Submit a transfer descriptor and transaction. */
            if (!bh_xhci_ring_is_full(&ring) && tracked_count < 4u) {
                bh_xhci_trb_t trb;
                bh_xhci_normal_trb_t n;
                uint32_t length = next_rng(rng) % 65u;
                uint64_t timeout = 500u + (next_rng(rng) % 500u);
                memset(&n, 0, sizeof(n));
                n.data_buffer = XHCI_TEST_BUFFER_DMA;
                n.length = length;
                n.ioc = true;
                assert(bh_xhci_trb_encode_normal(&n, 0u, &trb) == BH_XHCI_OK);
                bh_xhci_td_t td;
                if (bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK) {
                    bh_xhci_tx_params_t p;
                    uint64_t id = 0u;
                    memset(&p, 0, sizeof(p));
                    p.kind = BH_XHCI_TX_KIND_TRANSFER;
                    p.slot_id = 1u;
                    p.endpoint_id = 1u;
                    p.length = length;
                    p.buffer_dma = (length > 0u) ? XHCI_TEST_BUFFER_DMA : 0u;
                    p.timeout_ns = timeout;
                    if (bh_xhci_tx_begin(&mgr, &p, &id) == BH_XHCI_OK &&
                        bh_xhci_tx_mark_submitted(&mgr, id,
                                                  td.last_trb_dma) ==
                            BH_XHCI_OK) {
                        for (uint32_t k = 0u; k < 4u; k++) {
                            if (!tracked[k].active) {
                                tracked[k].active = true;
                                tracked[k].tx_id = id;
                                tracked[k].td = td;
                                tracked[k].length = length;
                                tracked[k].deadline_ns = deadline_of(timeout);
                                break;
                            }
                        }
                    } else {
                        assert(bh_xhci_ring_retire_td(&ring, &td) ==
                               BH_XHCI_OK);
                    }
                }
                completed_ops++;
            }
        } else if (op == 1u) {
            /* Complete a random outstanding transaction, with duplicate. */
            for (uint32_t attempt = 0u; attempt < 4u; attempt++) {
                uint32_t k = next_rng(rng) % 4u;
                if (!tracked[k].active) {
                    continue;
                }
                const bh_xhci_transaction_t *tx =
                    bh_xhci_tx_find(&mgr, tracked[k].tx_id);
                assert(tx != NULL);
                if (tx->state != BH_XHCI_TX_SUBMITTED) {
                    continue;
                }
                bh_xhci_transfer_event_t ev;
                uint64_t matched = 0u;
                memset(&ev, 0, sizeof(ev));
                ev.trb_pointer = tracked[k].td.last_trb_dma;
                ev.slot_id = 1u;
                ev.endpoint_id = 1u;
                uint32_t r = next_rng(rng) % 10u;
                if (r < 7u) {
                    ev.completion_code = BH_XHCI_CC_SUCCESS;
                    ev.transfer_length = 0u;
                } else if (r < 9u) {
                    ev.completion_code = BH_XHCI_CC_SHORT_PACKET;
                    ev.transfer_length = tracked[k].length == 0u
                                             ? 0u
                                             : next_rng(rng) %
                                                   (tracked[k].length + 1u);
                } else {
                    ev.completion_code = BH_XHCI_CC_USB_TRANSACTION_ERROR;
                    ev.transfer_length = 0u;
                }
                assert(bh_xhci_tx_on_transfer_event(
                           &mgr, bh_xhci_tx_generation(&mgr), &ev, &matched) ==
                       BH_XHCI_OK);
                assert(matched == tracked[k].tx_id);
                {
                    bh_xhci_status_t dup = bh_xhci_tx_on_transfer_event(
                        &mgr, bh_xhci_tx_generation(&mgr), &ev, &matched);
                    assert(dup == BH_XHCI_ERR_DUPLICATE ||
                           dup == BH_XHCI_ERR_STALE);
                }
                assert(bh_xhci_ring_retire_td(&ring, &tracked[k].td) ==
                       BH_XHCI_OK);
                assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) ==
                       BH_XHCI_OK);
                tracked[k].active = false;
                completed_ops++;
                break;
            }
        } else if (op == 2u) {
            /* Cancel a random outstanding transaction with ack. */
            for (uint32_t attempt = 0u; attempt < 4u; attempt++) {
                uint32_t k = next_rng(rng) % 4u;
                if (!tracked[k].active) {
                    continue;
                }
                const bh_xhci_transaction_t *tx =
                    bh_xhci_tx_find(&mgr, tracked[k].tx_id);
                if (tx->state != BH_XHCI_TX_SUBMITTED) {
                    continue;
                }
                assert(bh_xhci_tx_cancel(&mgr, tracked[k].tx_id) ==
                       BH_XHCI_IN_PROGRESS);
                assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) ==
                       BH_XHCI_ERR_BAD_STATE);
                assert(bh_xhci_tx_ack_cancel(&mgr, tracked[k].tx_id,
                                             BH_XHCI_OK) == BH_XHCI_OK);
                assert(bh_xhci_ring_retire_td(&ring, &tracked[k].td) ==
                       BH_XHCI_OK);
                assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) ==
                       BH_XHCI_OK);
                tracked[k].active = false;
                completed_ops++;
                break;
            }
        } else if (op == 3u) {
            /* Advance time and reclaim timed-out transactions after ack. */
            g_stress_now += next_rng(rng) % 300u;
            (void)bh_xhci_tx_tick(&mgr);
            for (uint32_t k = 0u; k < 4u; k++) {
                if (!tracked[k].active) {
                    continue;
                }
                const bh_xhci_transaction_t *tx =
                    bh_xhci_tx_find(&mgr, tracked[k].tx_id);
                if (tx != NULL &&
                    tx->state == BH_XHCI_TX_CANCEL_PENDING) {
                    assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) ==
                           BH_XHCI_ERR_BAD_STATE);
                    assert(bh_xhci_tx_ack_cancel(&mgr, tracked[k].tx_id,
                                                 BH_XHCI_OK) == BH_XHCI_OK);
                    assert(bh_xhci_ring_retire_td(&ring, &tracked[k].td) ==
                           BH_XHCI_OK);
                    assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) ==
                           BH_XHCI_OK);
                    tracked[k].active = false;
                    completed_ops++;
                }
            }
        } else if (op == 4u) {
            /* Controller reset invalidates all outstanding transactions. */
            if ((next_rng(rng) % 4u) == 0u && tracked_count > 0u) {
                uint32_t invalidated = bh_xhci_tx_on_controller_reset(&mgr);
                assert(invalidated <= tracked_count);
                for (uint32_t k = 0u; k < 4u; k++) {
                    if (!tracked[k].active) {
                        continue;
                    }
                    const bh_xhci_transaction_t *tx =
                        bh_xhci_tx_find(&mgr, tracked[k].tx_id);
                    if (tx != NULL) {
                        assert(tx->state == BH_XHCI_TX_CONTROLLER_RESET);
                        assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) ==
                               BH_XHCI_OK);
                    }
                    tracked[k].active = false;
                }
                assert(bh_xhci_ring_reset(&ring) == BH_XHCI_OK);
                completed_ops++;
            }
        } else {
            /* Ownership rejection must not change live transactions. */
            for (uint32_t attempt = 0u; attempt < 4u; attempt++) {
                uint32_t k = next_rng(rng) % 4u;
                if (!tracked[k].active) {
                    continue;
                }
                const bh_xhci_transaction_t *tx =
                    bh_xhci_tx_find(&mgr, tracked[k].tx_id);
                if (tx->state != BH_XHCI_TX_SUBMITTED) {
                    continue;
                }
                bh_xhci_transfer_event_t ev;
                uint64_t matched = 0u;
                memset(&ev, 0, sizeof(ev));
                ev.trb_pointer = tracked[k].td.last_trb_dma + 0x400000ull;
                ev.slot_id = 1u;
                ev.endpoint_id = 1u;
                ev.completion_code = BH_XHCI_CC_SUCCESS;
                assert(bh_xhci_tx_on_transfer_event(
                           &mgr, bh_xhci_tx_generation(&mgr), &ev, &matched) ==
                       BH_XHCI_ERR_NOT_FOUND);
                assert(matched == 0u);
                tx = bh_xhci_tx_find(&mgr, tracked[k].tx_id);
                assert(tx->state == BH_XHCI_TX_SUBMITTED);
                completed_ops++;
                break;
            }
        }
        {
            uint32_t now_count = 0u;
            for (uint32_t k = 0u; k < 4u; k++) {
                if (tracked[k].active) {
                    now_count++;
                }
            }
            assert(ring.active_count == now_count);
            assert(bh_xhci_tx_active_count(&mgr) == now_count);
        }
    }

    /* Clean up any remaining outstanding state deterministically. */
    for (uint32_t k = 0u; k < 4u; k++) {
        if (!tracked[k].active) {
            continue;
        }
        assert(bh_xhci_tx_cancel(&mgr, tracked[k].tx_id) ==
               BH_XHCI_IN_PROGRESS);
        assert(bh_xhci_tx_ack_cancel(&mgr, tracked[k].tx_id, BH_XHCI_OK) ==
               BH_XHCI_OK);
        assert(bh_xhci_ring_retire_td(&ring, &tracked[k].td) == BH_XHCI_OK);
        assert(bh_xhci_tx_release(&mgr, tracked[k].tx_id) == BH_XHCI_OK);
        tracked[k].active = false;
    }
    assert(bh_xhci_ring_is_empty(&ring));
    assert(bh_xhci_tx_active_count(&mgr) == 0u);
    (void)completed_ops;
    (void)deadline_of;
}

static uint64_t stress_simple_cmd(xhci_test_env_t *env,
                                  const bh_xhci_trb_t *cmd,
                                  uint16_t tx_slot,
                                  uint8_t *out_slot)
{
    uint64_t tx_id = 0u;
    bh_xhci_td_t td;
    bh_xhci_event_t events[4];
    uint32_t count;
    uint64_t matched = 0u;

    assert(xhci_test_submit_cmd(env, cmd, tx_slot, 0u, &tx_id, &td) ==
           BH_XHCI_OK);
    assert(bh_xhci_sim_ring_command(&env->sim) == BH_XHCI_OK);
    count = xhci_test_poll(env, events, 4u);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_COMMAND_COMPLETION);
    assert(events[0].decode_status == BH_XHCI_OK);
    assert(events[0].u.command.completion_code ==
           (uint8_t)BH_XHCI_CC_SUCCESS);
    assert(bh_xhci_tx_on_command_completion(
               &env->tx, bh_xhci_sim_generation(&env->sim),
               &events[0].u.command, &matched) == BH_XHCI_OK);
    assert(matched == tx_id);
    if (out_slot != NULL) {
        *out_slot = events[0].u.command.slot_id;
    }
    assert(bh_xhci_ring_retire_td(&env->cmd_ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_tx_release(&env->tx, tx_id) == BH_XHCI_OK);
    return tx_id;
}

static void phase2_random_sim_lifecycle(uint32_t *rng)
{
    xhci_test_env_t env;
    bh_xhci_trb_t cmd;
    bh_xhci_enable_slot_trb_t en;
    bh_xhci_address_device_trb_t addr;
    bh_xhci_configure_endpoint_trb_t cfg;
    uint8_t slot = 0u;

    xhci_test_env_init(&env);
    memset(&en, 0, sizeof(en));
    en.slot_type = 1u;
    assert(bh_xhci_trb_encode_enable_slot(&en, 0u, &cmd) == BH_XHCI_OK);
    (void)stress_simple_cmd(&env, &cmd, 0u, &slot);
    assert(slot != 0u);
    memset(&addr, 0, sizeof(addr));
    addr.input_context = 0x600000ull;
    addr.slot_id = slot;
    assert(bh_xhci_trb_encode_address_device(&addr, 0u, &cmd) == BH_XHCI_OK);
    (void)stress_simple_cmd(&env, &cmd, slot, NULL);
    memset(&cfg, 0, sizeof(cfg));
    cfg.input_context = 0x610000ull;
    cfg.slot_id = slot;
    assert(bh_xhci_trb_encode_configure_endpoint(&cfg, 0u, &cmd) ==
           BH_XHCI_OK);
    (void)stress_simple_cmd(&env, &cmd, slot, NULL);

    for (uint32_t iter = 0u; iter < 10000u; iter++) {
        uint64_t tx_ids[3];
        bh_xhci_td_t tds[3];
        bool accepted[3];
        uint32_t valid = 0u;
        uint32_t batch = (next_rng(rng) % 3u) + 1u;

        for (uint32_t j = 0u; j < batch; j++) {
            bh_xhci_trb_t trb;
            bh_xhci_sim_transfer_result_t res;
            uint32_t length = next_rng(rng) % 129u;
            bool dir_in = (next_rng(rng) & 1u) != 0u;
            uint64_t tx_id = 0u;
            bh_xhci_td_t td;
            if (bh_xhci_ring_is_full(&env.xfer_ring)) {
                break;
            }
            if (bh_xhci_prepare_bulk(XHCI_TEST_BUFFER_DMA, length, dir_in, 0u,
                                     &trb) != BH_XHCI_OK) {
                break;
            }
            if (xhci_test_submit_xfer(&env, slot, 1u, &trb, length, 0u,
                                      &tx_id, &td) != BH_XHCI_OK) {
                break;
            }
            memset(&res, 0, sizeof(res));
            uint32_t r = next_rng(rng) % 10u;
            if (r < 7u) {
                if ((next_rng(rng) % 3u) == 0u) {
                    res.delay_ns = (next_rng(rng) % 500u) + 1u;
                }
            } else if (r < 9u) {
                res.completion_code = (uint8_t)BH_XHCI_CC_SHORT_PACKET;
                res.residual = (length == 0u)
                                   ? 0u
                                   : next_rng(rng) % (length + 1u);
            } else {
                res.completion_code =
                    (uint8_t)BH_XHCI_CC_USB_TRANSACTION_ERROR;
            }
            if ((next_rng(rng) % 4u) == 0u) {
                res.duplicate = true;
            }
            assert(bh_xhci_sim_push_transfer_result(&env.sim, slot, 1u,
                                                    &res) == BH_XHCI_OK);
            tx_ids[valid] = tx_id;
            tds[valid] = td;
            accepted[valid] = false;
            valid++;
        }
        if (valid == 0u) {
            continue;
        }
        assert(bh_xhci_sim_ring_transfer(&env.sim, slot, 1u) == BH_XHCI_OK);

        for (uint32_t pass = 0u; pass < 2u; pass++) {
            bh_xhci_event_t events[16];
            uint32_t count = xhci_test_poll(&env, events, 16u);
            for (uint32_t e = 0u; e < count; e++) {
                if (events[e].kind != BH_XHCI_EVENT_TRANSFER ||
                    events[e].decode_status != BH_XHCI_OK) {
                    continue;
                }
                uint64_t matched = 0u;
                bh_xhci_status_t st = bh_xhci_tx_on_transfer_event(
                    &env.tx, bh_xhci_sim_generation(&env.sim),
                    &events[e].u.transfer, &matched);
                if (st == BH_XHCI_OK) {
                    for (uint32_t j = 0u; j < valid; j++) {
                        if (tx_ids[j] == matched) {
                            accepted[j] = true;
                        }
                    }
                } else {
                    assert(st == BH_XHCI_ERR_DUPLICATE ||
                           st == BH_XHCI_ERR_NOT_FOUND ||
                           st == BH_XHCI_ERR_STALE);
                }
            }
            if (pass == 0u) {
                assert(bh_xhci_sim_advance_ns(&env.sim, 1000u) == BH_XHCI_OK);
            }
        }
        for (uint32_t j = 0u; j < valid; j++) {
            assert(accepted[j]);
            assert(bh_xhci_ring_retire_td(&env.xfer_ring, &tds[j]) ==
                   BH_XHCI_OK);
            assert(bh_xhci_tx_release(&env.tx, tx_ids[j]) == BH_XHCI_OK);
        }
        assert(bh_xhci_ring_is_empty(&env.xfer_ring));
        assert(bh_xhci_tx_active_count(&env.tx) == 0u);
    }
}

int main(void)
{
    uint32_t rng = 0x9E3779B9u;
    phase1_random_ring_transaction(&rng);
    phase2_random_sim_lifecycle(&rng);
    printf("PASS: test_xhci_stress (20000 randomized ring/transaction ops)\n");
    return 0;
}
