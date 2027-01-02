// SPDX-License-Identifier: MIT
#include "xhci_test_fixtures.h"
#include <string.h>

uint64_t xhci_test_now_ns(void *ctx)
{
    xhci_test_env_t *env = (xhci_test_env_t *)ctx;
    return env->now_ns;
}

void xhci_test_on_timeout(void *ctx, uint64_t tx_id)
{
    xhci_test_env_t *env = (xhci_test_env_t *)ctx;
    if (env->timeout_count < XHCI_TEST_TX_CAPACITY) {
        env->timeout_ids[env->timeout_count] = tx_id;
        env->timeout_count++;
    }
}

void xhci_test_env_init(xhci_test_env_t *env)
{
    bh_xhci_ring_config_t rcfg;
    bh_xhci_event_ring_config_t ecfg;
    bh_xhci_sim_config_t scfg;
    bh_xhci_tx_manager_config_t tcfg;

    memset(env, 0, sizeof(*env));
    env->clock.now_ns = xhci_test_now_ns;

    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.trbs = env->cmd_trbs;
    rcfg.slot_active = env->cmd_active;
    rcfg.dma_base = XHCI_TEST_CMD_DMA;
    rcfg.trb_count = XHCI_TEST_RING_TRBS;
    rcfg.kind = BH_XHCI_RING_COMMAND;
    (void)bh_xhci_ring_init(&env->cmd_ring, &rcfg);

    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.trbs = env->xfer_trbs;
    rcfg.slot_active = env->xfer_active;
    rcfg.dma_base = XHCI_TEST_XFER_DMA;
    rcfg.trb_count = XHCI_TEST_RING_TRBS;
    rcfg.kind = BH_XHCI_RING_TRANSFER;
    (void)bh_xhci_ring_init(&env->xfer_ring, &rcfg);

    memset(env->ev_segments, 0, sizeof(env->ev_segments));
    env->ev_segments[0].dma_base = XHCI_TEST_EV_SEG0_DMA;
    env->ev_segments[0].storage = env->ev_storage[0];
    env->ev_segments[0].trb_count = XHCI_TEST_EVENT_TRBS;
    env->ev_segments[1].dma_base = XHCI_TEST_EV_SEG1_DMA;
    env->ev_segments[1].storage = env->ev_storage[1];
    env->ev_segments[1].trb_count = XHCI_TEST_EVENT_TRBS;
    memset(&ecfg, 0, sizeof(ecfg));
    ecfg.segments = env->ev_segments;
    ecfg.segment_count = XHCI_TEST_EVENT_SEGMENTS;
    (void)bh_xhci_event_ring_init(&env->ev_ring, &ecfg);

    memset(&scfg, 0, sizeof(scfg));
    scfg.command_ring = &env->cmd_ring;
    scfg.event_ring = &env->ev_ring;
    scfg.now_ns = 0u;
    (void)bh_xhci_sim_init(&env->sim, &scfg);
    (void)bh_xhci_sim_attach_transfer_ring(&env->sim, 1u, 1u,
                                            &env->xfer_ring);

    memset(&tcfg, 0, sizeof(tcfg));
    tcfg.entries = env->tx_entries;
    tcfg.capacity = XHCI_TEST_TX_CAPACITY;
    tcfg.clock = &env->clock;
    tcfg.clock_ctx = env;
    tcfg.on_timeout = xhci_test_on_timeout;
    tcfg.timeout_ctx = env;
    (void)bh_xhci_tx_init(&env->tx, &tcfg);
}

bh_xhci_status_t xhci_test_submit_cmd(xhci_test_env_t *env,
                                      const bh_xhci_trb_t *trb,
                                      uint16_t slot_id,
                                      uint64_t timeout_ns,
                                      uint64_t *out_tx_id,
                                      bh_xhci_td_t *out_td)
{
    bh_xhci_td_t td;
    bh_xhci_tx_params_t params;
    bh_xhci_status_t st;
    uint64_t tx_id = 0u;

    st = bh_xhci_ring_submit_trb(&env->cmd_ring, trb, &td);
    if (st != BH_XHCI_OK) {
        return st;
    }
    memset(&params, 0, sizeof(params));
    params.kind = BH_XHCI_TX_KIND_COMMAND;
    params.slot_id = slot_id;
    params.endpoint_id = 0u;
    params.timeout_ns = timeout_ns;
    st = bh_xhci_tx_begin(&env->tx, &params, &tx_id);
    if (st != BH_XHCI_OK) {
        (void)bh_xhci_ring_retire_td(&env->cmd_ring, &td);
        return st;
    }
    st = bh_xhci_tx_mark_submitted(&env->tx, tx_id, td.last_trb_dma);
    if (st != BH_XHCI_OK) {
        (void)bh_xhci_tx_release(&env->tx, tx_id);
        (void)bh_xhci_ring_retire_td(&env->cmd_ring, &td);
        return st;
    }
    if (out_tx_id != NULL) {
        *out_tx_id = tx_id;
    }
    if (out_td != NULL) {
        *out_td = td;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t xhci_test_submit_xfer(xhci_test_env_t *env,
                                       uint8_t slot_id,
                                       uint8_t endpoint_id,
                                       const bh_xhci_trb_t *trb,
                                       uint32_t length,
                                       uint64_t timeout_ns,
                                       uint64_t *out_tx_id,
                                       bh_xhci_td_t *out_td)
{
    bh_xhci_td_t td;
    bh_xhci_tx_params_t params;
    bh_xhci_status_t st;
    uint64_t tx_id = 0u;

    st = bh_xhci_ring_submit_trb(&env->xfer_ring, trb, &td);
    if (st != BH_XHCI_OK) {
        return st;
    }
    memset(&params, 0, sizeof(params));
    params.kind = BH_XHCI_TX_KIND_TRANSFER;
    params.slot_id = slot_id;
    params.endpoint_id = endpoint_id;
    params.buffer_dma = XHCI_TEST_BUFFER_DMA;
    params.length = length;
    params.timeout_ns = timeout_ns;
    st = bh_xhci_tx_begin(&env->tx, &params, &tx_id);
    if (st != BH_XHCI_OK) {
        (void)bh_xhci_ring_retire_td(&env->xfer_ring, &td);
        return st;
    }
    st = bh_xhci_tx_mark_submitted(&env->tx, tx_id, td.last_trb_dma);
    if (st != BH_XHCI_OK) {
        if (bh_xhci_tx_find(&env->tx, tx_id) != NULL) {
            (void)bh_xhci_tx_cancel(&env->tx, tx_id);
            (void)bh_xhci_tx_release(&env->tx, tx_id);
        }
        (void)bh_xhci_ring_retire_td(&env->xfer_ring, &td);
        return st;
    }
    if (out_tx_id != NULL) {
        *out_tx_id = tx_id;
    }
    if (out_td != NULL) {
        *out_td = td;
    }
    return BH_XHCI_OK;
}

bh_xhci_status_t xhci_test_submit_plan(xhci_test_env_t *env,
                                       uint8_t slot_id,
                                       uint8_t endpoint_id,
                                       const bh_xhci_transfer_plan_t *plan,
                                       uint64_t timeout_ns,
                                       uint64_t *out_tx_id,
                                       bh_xhci_td_t *out_td)
{
    bh_xhci_td_t td;
    bh_xhci_tx_params_t params;
    bh_xhci_status_t st;
    uint64_t tx_id = 0u;

    st = bh_xhci_submit_plan(&env->xfer_ring, plan, &td);
    if (st != BH_XHCI_OK) {
        return st;
    }
    memset(&params, 0, sizeof(params));
    params.kind = BH_XHCI_TX_KIND_TRANSFER;
    params.slot_id = slot_id;
    params.endpoint_id = endpoint_id;
    params.buffer_dma = XHCI_TEST_BUFFER_DMA;
    params.length = plan->data_length;
    params.timeout_ns = timeout_ns;
    st = bh_xhci_tx_begin(&env->tx, &params, &tx_id);
    if (st != BH_XHCI_OK) {
        (void)bh_xhci_ring_retire_td(&env->xfer_ring, &td);
        return st;
    }
    st = bh_xhci_tx_mark_submitted(&env->tx, tx_id, td.last_trb_dma);
    if (st != BH_XHCI_OK) {
        if (bh_xhci_tx_find(&env->tx, tx_id) != NULL) {
            (void)bh_xhci_tx_cancel(&env->tx, tx_id);
            (void)bh_xhci_tx_release(&env->tx, tx_id);
        }
        (void)bh_xhci_ring_retire_td(&env->xfer_ring, &td);
        return st;
    }
    if (out_tx_id != NULL) {
        *out_tx_id = tx_id;
    }
    if (out_td != NULL) {
        *out_td = td;
    }
    return BH_XHCI_OK;
}

uint32_t xhci_test_poll(xhci_test_env_t *env, bh_xhci_event_t *out,
                        uint32_t max_events)
{
    uint32_t count = 0u;
    if (bh_xhci_event_ring_poll(&env->ev_ring, max_events, out, &count) !=
        BH_XHCI_OK) {
        return 0u;
    }
    return count;
}
