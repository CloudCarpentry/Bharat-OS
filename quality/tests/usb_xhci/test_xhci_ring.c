// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_ring.h"

static void encode_normal_for(uint64_t buffer, uint32_t length,
                              bh_xhci_trb_t *out)
{
    bh_xhci_normal_trb_t n;
    memset(&n, 0, sizeof(n));
    n.data_buffer = buffer;
    n.length = length;
    n.ioc = true;
    assert(bh_xhci_trb_encode_normal(&n, 0u, out) == BH_XHCI_OK);
}

static void test_config_validation(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[16];
    uint8_t active[16];
    bh_xhci_ring_config_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = trbs;
    cfg.slot_active = active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 16u;
    cfg.kind = BH_XHCI_RING_TRANSFER;

    cfg.trbs = NULL;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_INVALID_ARG);
    cfg.trbs = trbs;
    cfg.slot_active = NULL;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_INVALID_ARG);
    cfg.slot_active = active;
    cfg.trb_count = 1u;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_LENGTH);
    cfg.trb_count = BH_XHCI_MAX_RING_TRBS + 1u;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_LENGTH);
    cfg.trb_count = 16u;
    cfg.dma_base = 0x100008ull;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_ALIGNMENT);
    cfg.dma_base = 0u;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_ALIGNMENT);
    cfg.dma_base = 0x1FF10ull; /* 16 TRBs = 256 bytes crosses 64 KiB */
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_ALIGNMENT);
    cfg.dma_base = 0x100000ull;
    cfg.kind = (bh_xhci_ring_kind_t)7;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_ERR_INVALID_ARG);
}

typedef struct {
    uint32_t releases;
    uint32_t publishes;
    uint32_t acquires;
    uint32_t consumes;
    uint64_t last_dma;
    size_t last_bytes;
} hook_state_t;

static void hook_release(void *ctx)
{
    ((hook_state_t *)ctx)->releases++;
}
static void hook_publish(void *ctx, uint64_t dma, size_t bytes)
{
    hook_state_t *h = (hook_state_t *)ctx;
    h->publishes++;
    h->last_dma = dma;
    h->last_bytes = bytes;
}
static void hook_acquire(void *ctx)
{
    ((hook_state_t *)ctx)->acquires++;
}
static void hook_consume(void *ctx, uint64_t dma, size_t bytes)
{
    (void)dma;
    (void)bytes;
    ((hook_state_t *)ctx)->consumes++;
}

static void test_init_link_and_full_backpressure(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[4];
    uint8_t active[4];
    bh_xhci_ring_config_t cfg;
    bh_xhci_trb_t trb;
    bh_xhci_td_t tds[3];
    bh_xhci_td_t td;
    bh_xhci_link_trb_t link;
    hook_state_t hooks;

    memset(&hooks, 0, sizeof(hooks));
    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = trbs;
    cfg.slot_active = active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 4u;
    cfg.kind = BH_XHCI_RING_TRANSFER;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);
    assert(ring.usable == 3u);
    assert(ring.producer_cycle == 1u);
    assert(ring.enqueue_index == 0u);
    assert(bh_xhci_ring_is_empty(&ring));
    assert(!bh_xhci_ring_is_full(&ring));
    assert(bh_xhci_ring_free_trbs(&ring) == 3u);
    assert(bh_xhci_ring_enqueue_dma(&ring) == 0x100000ull);

    assert(bh_xhci_trb_decode_link(&trbs[3], &link) == BH_XHCI_OK);
    assert(link.segment_pointer == 0x100000ull);
    assert(link.tc);
    assert(!link.chain && !link.ioc);
    assert(bh_xhci_trb_cycle(&trbs[3]) == 1u);
    assert(bh_xhci_trb_type(&trbs[3]) == BH_XHCI_TRB_LINK);

    for (uint32_t i = 0u; i < 3u; i++) {
        encode_normal_for(0x200000ull + i * 0x100ull, 8u, &trb);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &tds[i]) == BH_XHCI_OK);
        assert(tds[i].last_trb_dma == 0x100000ull + i * 16u);
        assert(tds[i].first_index == i);
        assert(tds[i].last_cycle == 1u);
        assert(bh_xhci_trb_cycle(&trbs[i]) == 1u);
    }
    assert(ring.active_count == 3u);
    assert(ring.wraps == 1u);
    assert(ring.enqueue_index == 0u);
    assert(ring.producer_cycle == 0u);
    assert(bh_xhci_ring_is_full(&ring));
    assert(!bh_xhci_ring_is_empty(&ring));
    assert(bh_xhci_ring_free_trbs(&ring) == 0u);
    assert(bh_xhci_trb_cycle(&trbs[3]) == 1u);

    /* Full ring rejects submission and does not overwrite any slot. */
    {
        bh_xhci_trb_t before[4];
        memcpy(before, trbs, sizeof(before));
        encode_normal_for(0x999000ull, 32u, &trb);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) ==
               BH_XHCI_ERR_RING_FULL);
        assert(memcmp(before, trbs, sizeof(before)) == 0);
        assert(ring.rejected_full == 1u);
        assert(ring.active_count == 3u);
        assert(ring.enqueue_index == 0u);
        assert(ring.producer_cycle == 0u);
    }

    /* Stale/wrong-cycle retire and double retire fail closed. */
    assert(bh_xhci_ring_retire_td(&ring, &tds[0]) == BH_XHCI_OK);
    assert(bh_xhci_ring_retire_td(&ring, &tds[0]) == BH_XHCI_ERR_STALE);
    assert(ring.active_count == 2u);

    /* Enqueue can reuse slot 0 with the new cycle 0. */
    encode_normal_for(0x300000ull, 16u, &trb);
    assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
    assert(td.first_index == 0u);
    assert(td.last_cycle == 0u);
    assert(bh_xhci_trb_cycle(&trbs[0]) == 0u);
    assert(ring.active_count == 3u);
    assert(bh_xhci_ring_is_full(&ring));

    /* Old TD (cycle 1) must not retire the reused slot 0. */
    assert(bh_xhci_ring_retire_td(&ring, &tds[0]) == BH_XHCI_ERR_STALE);

    /* Retire middle slot out of order. */
    assert(bh_xhci_ring_retire_td(&ring, &tds[1]) == BH_XHCI_OK);
    assert(bh_xhci_ring_retire_td(&ring, &tds[2]) == BH_XHCI_OK);
    assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_ring_is_empty(&ring));

    /* Reset clears active state, cycle and rewrites the link. */
    encode_normal_for(0x300000ull, 16u, &trb);
    assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
    (void)bh_xhci_ring_reset(&ring);
    assert(ring.active_count == 0u);
    assert(ring.enqueue_index == 0u);
    assert(ring.producer_cycle == 1u);
    assert(bh_xhci_ring_is_empty(&ring));
    assert(bh_xhci_trb_cycle(&trbs[3]) == 1u);
    assert(bh_xhci_trb_cycle(&trbs[0]) == 0u);

    /* Memory hooks fire on publication. */
    memset(&hooks, 0, sizeof(hooks));
    {
        bh_xhci_mem_hooks_t mem_hooks;
        memset(&mem_hooks, 0, sizeof(mem_hooks));
        mem_hooks.release = hook_release;
        mem_hooks.publish = hook_publish;
        mem_hooks.acquire = hook_acquire;
        mem_hooks.consume = hook_consume;
        cfg.mem = &mem_hooks;
        cfg.mem_ctx = &hooks;
        assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);
        assert(hooks.releases >= 1u && hooks.publishes >= 1u);
        uint32_t pub_before = hooks.publishes;
        uint32_t rel_before = hooks.releases;
        encode_normal_for(0x400000ull, 8u, &trb);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
        assert(hooks.publishes == pub_before + 1u);
        assert(hooks.releases == rel_before + 1u);
        assert(hooks.last_dma == 0x100000ull);
        assert(hooks.last_bytes == 16u);
        cfg.mem = NULL;
        cfg.mem_ctx = NULL;
    }
}

static void test_cycle_and_wrap_sequence(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[4];
    uint8_t active[4];
    bh_xhci_ring_config_t cfg;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;

    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = trbs;
    cfg.slot_active = active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 4u;
    cfg.kind = BH_XHCI_RING_COMMAND;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);

    for (uint32_t i = 0u; i < 20u; i++) {
        bh_xhci_disable_slot_trb_t dis;
        memset(&dis, 0, sizeof(dis));
        dis.slot_id = 1u;
        assert(bh_xhci_trb_encode_disable_slot(&dis, 0u, &trb) == BH_XHCI_OK);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
        uint32_t slot = i % 3u;
        uint8_t expected_cycle = (uint8_t)(1u ^ ((i / 3u) & 1u));
        assert(td.first_index == slot);
        assert(td.last_cycle == expected_cycle);
        assert(bh_xhci_trb_cycle(&trbs[slot]) == expected_cycle);
        assert(td.last_trb_dma == 0x100000ull + slot * 16u);
        assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    }
    assert(ring.submissions == 20u);
    assert(ring.retirements == 20u);
    assert(ring.wraps == 6u);
    assert(bh_xhci_ring_is_empty(&ring));
    assert(ring.enqueue_index == 2u);
    assert(ring.producer_cycle == 1u);
}

static void test_td_builder_and_type_checks(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[4];
    uint8_t active[4];
    bh_xhci_ring_config_t cfg;
    bh_xhci_td_builder_t b;
    bh_xhci_td_t td;
    bh_xhci_trb_t trb;
    bh_xhci_link_trb_t link;

    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = trbs;
    cfg.slot_active = active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 4u;
    cfg.kind = BH_XHCI_RING_TRANSFER;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);

    /* Submit a command TRB to a transfer ring. */
    {
        bh_xhci_enable_slot_trb_t en;
        memset(&en, 0, sizeof(en));
        assert(bh_xhci_trb_encode_enable_slot(&en, 0u, &trb) == BH_XHCI_OK);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_ERR_TYPE);
    }
    /* Submit a link TRB directly is rejected. */
    assert(bh_xhci_trb_decode_link(&trbs[3], &link) == BH_XHCI_OK);
    memcpy(trb.bytes, trbs[3].bytes, 16u);
    assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_ERR_TYPE);

    /* Multi-TRB TD commit and retire. */
    assert(bh_xhci_td_begin(&b, &ring) == BH_XHCI_OK);
    encode_normal_for(0x500000ull, 8u, &trb);
    assert(bh_xhci_td_push(&b, &trb) == BH_XHCI_OK);
    encode_normal_for(0x500100ull, 16u, &trb);
    assert(bh_xhci_td_push(&b, &trb) == BH_XHCI_OK);
    assert(bh_xhci_td_commit(&b, &td) == BH_XHCI_OK);
    assert(td.trb_count == 2u);
    assert(td.first_index == 0u);
    assert(td.last_trb_dma == 0x100010ull);
    assert(ring.active_count == 2u);
    assert(bh_xhci_ring_retire_td(&ring, &td) == BH_XHCI_OK);
    assert(bh_xhci_ring_is_empty(&ring));

    /* Abort rolls back reserved slots and producer state. */
    assert(bh_xhci_td_begin(&b, &ring) == BH_XHCI_OK);
    encode_normal_for(0x510000ull, 8u, &trb);
    assert(bh_xhci_td_push(&b, &trb) == BH_XHCI_OK);
    encode_normal_for(0x510100ull, 8u, &trb);
    assert(bh_xhci_td_push(&b, &trb) == BH_XHCI_OK);
    assert(ring.active_count == 2u);
    bh_xhci_td_abort(&b);
    assert(ring.active_count == 0u);
    assert(ring.enqueue_index == 2u);
    assert(ring.producer_cycle == 1u);
    assert(bh_xhci_ring_is_empty(&ring));
    assert(bh_xhci_trb_cycle(&trbs[3]) == 1u);

    /* Builder fails on full and can abort cleanly. */
    for (uint32_t i = 0u; i < 2u; i++) {
        encode_normal_for(0x520000ull + i * 16u, 8u, &trb);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
    }
    assert(bh_xhci_td_begin(&b, &ring) == BH_XHCI_OK);
    encode_normal_for(0x530000ull, 8u, &trb);
    assert(bh_xhci_td_push(&b, &trb) == BH_XHCI_OK);
    assert(bh_xhci_td_push(&b, &trb) == BH_XHCI_ERR_RING_FULL);
    bh_xhci_td_abort(&b);
    assert(ring.active_count == 2u);
    assert(ring.enqueue_index == 1u);
    assert(ring.producer_cycle == 0u);
    assert(bh_xhci_trb_cycle(&trbs[3]) == 1u);
}

static void test_command_ring_type_and_capacity(void)
{
    bh_xhci_ring_t ring;
    bh_xhci_trb_t trbs[16];
    uint8_t active[16];
    bh_xhci_ring_config_t cfg;
    bh_xhci_trb_t trb;
    bh_xhci_td_t td;

    memset(&cfg, 0, sizeof(cfg));
    cfg.trbs = trbs;
    cfg.slot_active = active;
    cfg.dma_base = 0x100000ull;
    cfg.trb_count = 16u;
    cfg.kind = BH_XHCI_RING_COMMAND;
    assert(bh_xhci_ring_init(&ring, &cfg) == BH_XHCI_OK);
    encode_normal_for(0x600000ull, 8u, &trb);
    assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_ERR_TYPE);
    for (uint32_t i = 0u; i < 15u; i++) {
        bh_xhci_enable_slot_trb_t en;
        memset(&en, 0, sizeof(en));
        en.slot_type = 1u;
        assert(bh_xhci_trb_encode_enable_slot(&en, 0u, &trb) == BH_XHCI_OK);
        assert(bh_xhci_ring_submit_trb(&ring, &trb, &td) == BH_XHCI_OK);
    }
    assert(bh_xhci_ring_is_full(&ring));
    assert(ring.wraps == 1u);
    assert(ring.producer_cycle == 0u);
}

int main(void)
{
    test_config_validation();
    test_init_link_and_full_backpressure();
    test_cycle_and_wrap_sequence();
    test_td_builder_and_type_checks();
    test_command_ring_type_and_capacity();
    printf("PASS: test_xhci_ring\n");
    return 0;
}
