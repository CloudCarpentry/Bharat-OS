// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "xhci_event.h"
#include "xhci_trb.h"

typedef struct {
    uint32_t seg;
    uint32_t idx;
    uint8_t cycle;
} ev_prod_t;

typedef struct {
    bh_xhci_event_segment_t segs[2];
    bh_xhci_trb_t storage[2][16];
    bh_xhci_event_ring_t ring;
    ev_prod_t prod;
} ev_test_t;

static void ev_test_init(ev_test_t *t)
{
    bh_xhci_event_ring_config_t cfg;
    memset(t, 0, sizeof(*t));
    t->segs[0].dma_base = 0x301000ull;
    t->segs[0].storage = t->storage[0];
    t->segs[0].trb_count = 16u;
    t->segs[1].dma_base = 0x311000ull;
    t->segs[1].storage = t->storage[1];
    t->segs[1].trb_count = 16u;
    memset(&cfg, 0, sizeof(cfg));
    cfg.segments = t->segs;
    cfg.segment_count = 2u;
    assert(bh_xhci_event_ring_init(&t->ring, &cfg) == BH_XHCI_OK);
    t->prod.seg = 0u;
    t->prod.idx = 0u;
    t->prod.cycle = 1u;
}

static void ev_prod_put(ev_test_t *t, const bh_xhci_trb_t *template)
{
    bh_xhci_trb_t trb = *template;
    bh_xhci_event_segment_t *seg = &t->segs[t->prod.seg];
    bh_xhci_trb_set_cycle(&trb, t->prod.cycle);
    seg->storage[t->prod.idx] = trb;
    t->prod.idx++;
    if (t->prod.idx >= seg->trb_count) {
        t->prod.idx = 0u;
        t->prod.seg++;
        if (t->prod.seg >= 2u) {
            t->prod.seg = 0u;
            t->prod.cycle ^= 1u;
        }
    }
}

static bh_xhci_trb_t make_cmd_event(uint64_t ptr, uint8_t slot)
{
    bh_xhci_command_completion_event_t ev;
    bh_xhci_trb_t trb;
    memset(&ev, 0, sizeof(ev));
    ev.command_trb_pointer = ptr;
    ev.completion_parameter = 0x1234u;
    ev.completion_code = BH_XHCI_CC_SUCCESS;
    ev.slot_id = slot;
    assert(bh_xhci_trb_encode_command_completion_event(&ev, 0u, &trb) ==
           BH_XHCI_OK);
    return trb;
}

static void test_init_validation(void)
{
    ev_test_t t;
    bh_xhci_event_ring_config_t cfg;
    memset(&t, 0, sizeof(t));
    t.segs[0].dma_base = 0x300008ull; /* misaligned */
    t.segs[0].storage = t.storage[0];
    t.segs[0].trb_count = 16u;
    memset(&cfg, 0, sizeof(cfg));
    cfg.segments = t.segs;
    cfg.segment_count = 1u;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_ALIGNMENT);
    t.segs[0].dma_base = 0x300000ull;
    t.segs[0].trb_count = 15u;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_LENGTH);
    t.segs[0].trb_count = 16u;
    t.segs[0].storage = NULL;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_INVALID_ARG);
    t.segs[0].storage = t.storage[0];
    cfg.segment_count = 0u;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_LENGTH);
    cfg.segment_count = BH_XHCI_MAX_EVENT_SEGMENTS + 1u;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_LENGTH);
    cfg.segments = NULL;
    cfg.segment_count = 1u;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_INVALID_ARG);
    /* Crossing 64 KiB boundary rejected. */
    t.segs[0].dma_base = 0x30FF00ull;
    t.segs[0].trb_count = 32u;
    memset(&cfg, 0, sizeof(cfg));
    cfg.segments = t.segs;
    cfg.segment_count = 1u;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_ERR_ALIGNMENT);
}

static void test_poll_and_decode(void)
{
    ev_test_t t;
    bh_xhci_event_t events[32];
    uint32_t count = 0u;
    bh_xhci_trb_t trb;

    ev_test_init(&t);
    assert(bh_xhci_event_ring_dequeue_pointer(&t.ring) == 0x301000ull);
    assert(bh_xhci_event_ring_cycle(&t.ring) == 1u);

    /* 1. Valid command completion. */
    trb = make_cmd_event(0x100000ull, 1u);
    ev_prod_put(&t, &trb);
    assert(bh_xhci_event_ring_poll(&t.ring, 1u, events, &count) == BH_XHCI_OK);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_COMMAND_COMPLETION);
    assert(events[0].decode_status == BH_XHCI_OK);
    assert(events[0].cycle == 1u);
    assert(events[0].u.command.command_trb_pointer == 0x100000ull);
    assert(events[0].u.command.completion_parameter == 0x1234u);
    assert(events[0].u.command.slot_id == 1u);
    assert(bh_xhci_event_ring_dequeue_pointer(&t.ring) == 0x301010ull);

    /* 2. Malformed transfer event: reserved control bit set. */
    {
        bh_xhci_transfer_event_t te;
        memset(&te, 0, sizeof(te));
        te.trb_pointer = 0x200040ull;
        te.completion_code = BH_XHCI_CC_SUCCESS;
        te.endpoint_id = 1u;
        te.slot_id = 1u;
        assert(bh_xhci_trb_encode_transfer_event(&te, 0u, &trb) == BH_XHCI_OK);
        bh_xhci_write_le32(trb.bytes + 12u,
                           bh_xhci_read_le32(trb.bytes + 12u) | 0x2u);
        ev_prod_put(&t, &trb);
    }
    assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) == BH_XHCI_OK);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_TRANSFER);
    assert(events[0].decode_status == BH_XHCI_ERR_RESERVED);
    assert(t.ring.events_malformed == 1u);
    assert(t.ring.events_rejected == 1u);

    /* 3. Unknown event TRB type is consumed and rejected. */
    memset(&trb, 0, sizeof(trb));
    bh_xhci_write_le32(trb.bytes + 12u, 0x3Fu << 10u);
    ev_prod_put(&t, &trb);
    assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) == BH_XHCI_OK);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_UNKNOWN);
    assert(events[0].decode_status == BH_XHCI_ERR_UNSUPPORTED);
    assert(t.ring.events_unknown == 1u);
    assert(t.ring.events_rejected == 2u);

    /* 4. Stale event (wrong cycle) is not consumed. */
    {
        uint32_t seg_idx = t.prod.idx;
        trb = make_cmd_event(0x100020ull, 1u);
        bh_xhci_trb_set_cycle(&trb, 0u); /* consumer expects cycle 1 */
        t.segs[t.prod.seg].storage[seg_idx] = trb;
        uint64_t before = bh_xhci_event_ring_dequeue_pointer(&t.ring);
        assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) ==
               BH_XHCI_OK);
        assert(count == 0u);
        assert(bh_xhci_event_ring_dequeue_pointer(&t.ring) == before);
    }
    /* Overwrite the same slot with a valid-cycle event. */
    trb = make_cmd_event(0x100020ull, 1u);
    ev_prod_put(&t, &trb);
    assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) == BH_XHCI_OK);
    assert(count == 1u);
    assert(events[0].decode_status == BH_XHCI_OK);

    /* 5. Bounded polling stops at max_events. */
    for (uint32_t i = 0u; i < 3u; i++) {
        trb = make_cmd_event(0x100040ull + i * 16u, 1u);
        ev_prod_put(&t, &trb);
    }
    assert(bh_xhci_event_ring_poll(&t.ring, 2u, events, &count) == BH_XHCI_OK);
    assert(count == 2u);
    assert(bh_xhci_event_ring_poll(&t.ring, 1u, events, &count) == BH_XHCI_OK);
    assert(count == 1u);
    assert(bh_xhci_event_ring_poll(&t.ring, 1u, events, &count) == BH_XHCI_OK);
    assert(count == 0u);

    /* 6. Cross a segment boundary without toggling the consumer cycle. */
    for (uint32_t i = 0u; i < 9u; i++) {
        trb = make_cmd_event(0x100100ull + i * 16u, 1u);
        ev_prod_put(&t, &trb);
    }
    for (uint32_t i = 0u; i < 3u; i++) {
        trb = make_cmd_event(0x100200ull + i * 16u, 1u);
        ev_prod_put(&t, &trb);
    }
    assert(bh_xhci_event_ring_poll(&t.ring, 100u, events, &count) ==
           BH_XHCI_OK);
    assert(count == 12u);
    assert(bh_xhci_event_ring_cycle(&t.ring) == 1u);
    assert(bh_xhci_event_ring_dequeue_pointer(&t.ring) ==
           0x311000ull + 3u * 16u);
    for (uint32_t i = 0u; i < count; i++) {
        assert(events[i].decode_status == BH_XHCI_OK);
        assert(events[i].kind == BH_XHCI_EVENT_COMMAND_COMPLETION);
    }

    /* 7. Wrap from last segment to first toggles CCS and increments wraps. */
    for (uint32_t i = 0u; i < 13u; i++) {
        trb = make_cmd_event(0x100300ull + i * 16u, 1u);
        ev_prod_put(&t, &trb); /* seg1 idx3..15, cycle 1 */
    }
    for (uint32_t i = 0u; i < 3u; i++) {
        trb = make_cmd_event(0x100500ull + i * 16u, 1u);
        ev_prod_put(&t, &trb); /* seg0 idx0..2, cycle 0 */
    }
    assert(bh_xhci_event_ring_poll(&t.ring, 100u, events, &count) ==
           BH_XHCI_OK);
    assert(count == 16u);
    for (uint32_t i = 0u; i < 13u; i++) {
        assert(events[i].cycle == 1u);
    }
    for (uint32_t i = 13u; i < 16u; i++) {
        assert(events[i].cycle == 0u);
        assert(events[i].decode_status == BH_XHCI_OK);
    }
    assert(bh_xhci_event_ring_cycle(&t.ring) == 0u);
    assert(bh_xhci_event_ring_dequeue_pointer(&t.ring) ==
           0x301000ull + 3u * 16u);
    assert(t.ring.wraps == 1u);
    assert(t.ring.events_consumed == 1u + 1u + 1u + 1u + 3u + 12u + 16u);

    /* 8. Port status change event decode. */
    {
        bh_xhci_port_status_change_event_t psc;
        memset(&psc, 0, sizeof(psc));
        psc.port_id = 2u;
        psc.completion_code = BH_XHCI_CC_SUCCESS;
        assert(bh_xhci_trb_encode_port_status_change_event(&psc, 0u, &trb) ==
               BH_XHCI_OK);
        /* producer is at seg1 idx3 cycle0 (after wrap) */
        ev_prod_put(&t, &trb);
    }
    assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) == BH_XHCI_OK);
    assert(count == 1u);
    assert(events[0].kind == BH_XHCI_EVENT_PORT_STATUS_CHANGE);
    assert(events[0].decode_status == BH_XHCI_OK);
    assert(events[0].u.port.port_id == 2u);
    assert(events[0].u.port.completion_code == BH_XHCI_CC_SUCCESS);
}

static uint32_t g_consumes;
static uint32_t g_acquires;
static void consume_hook(void *ctx, uint64_t dma, size_t bytes)
{
    (void)ctx;
    (void)dma;
    (void)bytes;
    g_consumes++;
}
static void acquire_hook(void *ctx)
{
    (void)ctx;
    g_acquires++;
}

static void test_hooks_and_reset(void)
{
    ev_test_t t;
    bh_xhci_event_ring_config_t cfg;
    bh_xhci_mem_hooks_t hooks;
    bh_xhci_event_t events[4];
    uint32_t count = 0u;
    bh_xhci_trb_t trb;

    ev_test_init(&t);
    memset(&hooks, 0, sizeof(hooks));
    hooks.consume = consume_hook;
    hooks.acquire = acquire_hook;
    g_consumes = 0u;
    g_acquires = 0u;
    memset(&cfg, 0, sizeof(cfg));
    cfg.segments = t.segs;
    cfg.segment_count = 2u;
    cfg.mem = &hooks;
    assert(bh_xhci_event_ring_init(&t.ring, &cfg) == BH_XHCI_OK);
    t.prod.seg = 0u;
    t.prod.idx = 0u;
    t.prod.cycle = 1u;
    trb = make_cmd_event(0x100000ull, 1u);
    ev_prod_put(&t, &trb);
    trb = make_cmd_event(0x100010ull, 1u);
    ev_prod_put(&t, &trb);
    /* Consume hook is called for both valid events and the empty probe. */
    assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) == BH_XHCI_OK);
    assert(count == 2u);
    assert(g_consumes >= 2u);
    assert(g_acquires >= 2u);
    assert(bh_xhci_event_ring_reset(&t.ring) == BH_XHCI_OK);
    assert(bh_xhci_event_ring_dequeue_pointer(&t.ring) == 0x301000ull);
    assert(bh_xhci_event_ring_cycle(&t.ring) == 1u);
    /* Storage was cleared so old events are not replayed. */
    assert(bh_xhci_event_ring_poll(&t.ring, 4u, events, &count) == BH_XHCI_OK);
    assert(count == 0u);
}

int main(void)
{
    test_init_validation();
    test_poll_and_decode();
    test_hooks_and_reset();
    printf("PASS: test_xhci_event_ring\n");
    return 0;
}
